// TorBox REST client (https://api.torbox.app/v1/api).
#include "app.h"

#include <stdio.h>
#include <openssl/evp.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static char g_api_base[256];

void tb_init(void) {
    const char *base = getenv("TORBOX_API_BASE"); // host tests point this at tests/mock_torbox.py
    snprintf(g_api_base, sizeof g_api_base, "%s", base ? base : "https://api.torbox.app/v1/api");
}

// True when an answer rejects the key itself. (An account that may not do something is not that.)
static int key_rejected(int status, const sbuf *b) {
    char code[64] = "";
    if (status >= 400 && b->data) json_string(json_find(b->data, "error"), code, sizeof code);
    return status == 401 || !strcmp(code, "BAD_TOKEN") || !strcmp(code, "NO_AUTH");
}

int tb_get(const char *path_and_query, const char *key, sbuf *body, char *err, size_t errlen) {
    char url[2048];
    snprintf(url, sizeof url, "%s/%s", g_api_base, path_and_query);
    int status = net_request("GET", url, key, NULL, body, NULL, err, errlen);
    memset(url, 0, sizeof url); // may hold the key (requestdl)
    if (key && key_rejected(status, body)) accounts_refused(PROV_TORBOX, key);
    return status;
}

int tb_get_public(const char *path_and_query, long timeout_ms, sbuf *body) {
    char url[1024];
    snprintf(url, sizeof url, "%s/%s", g_api_base, path_and_query);
    return net_get_within(url, timeout_ms, body);
}

// Puts TorBox's "detail" (or "error") of a failed response into err.
static void api_error(const sbuf *b, int status, char *err, size_t errlen) {
    char detail[300] = "", code[64] = "";
    if (b->data) {
        json_string(json_find(b->data, "detail"), detail, sizeof detail);
        json_string(json_find(b->data, "error"), code, sizeof code);
    }
    if (detail[0]) snprintf(err, errlen, "%s%s%s", detail, code[0] ? " " : "", code);
    else snprintf(err, errlen, "TorBox answered HTTP %d", status);
}

// Web Downloads have their own cache namespace. The key is TorBox's
// identifier for this exact URL, unrelated to a torrent's info hash.
int tb_web_cached(const char *link) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    if (!EVP_Digest(link, strlen(link), digest, &n, EVP_md5(), NULL) || n != 16) return -1;
    char hash[33], key[256], path[128], err[256] = "";
    for (unsigned i = 0; i < n; ++i) snprintf(hash + 2 * i, 3, "%02x", digest[i]);
    if (cred_get(PROV_TORBOX, key, sizeof key)) return -1;
    snprintf(path, sizeof path, "webdl/checkcached?hash=%s&format=object&list_files=true", hash);
    sbuf b;
    sb_init(&b);
    char url[512];
    snprintf(url, sizeof url, "%s/%s", g_api_base, path);
    int status = net_request_within("GET", url, key, NULL, 6000, &b, err, sizeof err);
    if (key_rejected(status, &b)) accounts_refused(PROV_TORBOX, key);
    memset(key, 0, sizeof key);
    int cached = -1;
    const char *data = json_find(b.data, "data");
    if (status == 200 && json_bool(json_find(b.data, "success")) == 1 && data) {
        if (*data == '{') {
            const char *item = json_find(data, hash);
            if (!item) {
                for (int i = 0; i < 32; ++i) hash[i] = (char)toupper((unsigned char)hash[i]);
                item = json_find(data, hash);
            }
            cached = item && (*item == '{' || *item == '[' || json_bool(item) == 1);
        } else if (*data == '[') cached = json_array_first(data) != NULL;
    }
    sb_free(&b);
    return cached;
}

// A slow create can take tens of seconds. Never replay it to poll state.
int tb_web_add(const char *link, sbuf *result, char *err, size_t errlen) {
    char key[256], url[384], form[6300] = "link=";
    if (cred_get(PROV_TORBOX, key, sizeof key)) return 401;
    snprintf(url, sizeof url, "%s/webdl/createwebdownload", g_api_base);
    url_encode(link, form + 5, sizeof form - 60);
    strcat(form, "&details=true&add_only_if_cached=false");
    sbuf b;
    sb_init(&b);
    int status = net_form_within(url, key, form, 60000, &b, err, errlen);
    if (key_rejected(status, &b)) accounts_refused(PROV_TORBOX, key);
    memset(key, 0, sizeof key);
    const char *data = json_find(b.data, "data");
    long long id = json_num(json_find(data, "webdownload_id"), -1);
    if (id <= 0) id = json_num(json_find(data, "id"), -1);
    if (id <= 0) id = json_num(json_find(json_find(data, "details"), "id"), -1);
    // A queued ID isn't a Web Download ID. Follow queued items in the library.
    int ok = status >= 200 && status < 300 && json_bool(json_find(b.data, "success")) == 1;
    if (ok) {
        sb_puts(result, "{\"ok\":true,\"added\":true");
        if (id > 0) sb_printf(result, ",\"web_id\":\"%lld\"", id);
        sb_puts(result, "}");
    } else if (status) api_error(&b, status, err, errlen);
    else snprintf(err, errlen, "TorBox did not answer. Check Web Downloads before adding this link again.");
    sb_free(&b);
    return ok ? 200 : status == 401 || status == 429 ? status : 502;
}

// Check one item without mutating it. download_finished can precede
// availability by minutes. requestdl is authoritative, never download_finished.
static int web_ready(const char *item, long long id, const char *key) {
    if (json_num(json_find(item, "id"), -1) != id || json_bool(json_find(item, "download_present")) != 1) return 0;
    char state[64] = "";
    json_string(json_find(item, "download_state"), state, sizeof state);
    if (!strcmp(state, "processing") || !strcmp(state, "downloading")) return 0;
    const char *file = json_array_first(json_find(item, "files"));
    long long fid = json_num(json_find(file, "id"), -1);
    if (fid < 0) return 0;
    char escaped[800], url[1400], err[256] = "";
    url_encode(key, escaped, sizeof escaped);
    snprintf(url, sizeof url, "%s/webdl/requestdl?token=%s&web_id=%lld&file_id=%lld&redirect=false&zip_link=false",
             g_api_base, escaped, id, fid);
    sbuf b;
    sb_init(&b);
    int status = net_request_within("GET", url, key, NULL, 8000, &b, err, sizeof err);
    memset(url, 0, sizeof url);
    memset(escaped, 0, sizeof escaped);
    const char *direct = json_find(b.data, "data");
    int ready = status == 200 && json_bool(json_find(b.data, "success")) == 1 && direct &&
                (!strncmp(direct, "\"https://", 9) || !strncmp(direct, "\"http://", 8));
    if (b.data) memset(b.data, 0, b.len);
    sb_free(&b);
    return ready;
}

void tb_web_status(long long id, sbuf *result) {
    char url[384], key[256], err[256] = "";
    sbuf b;
    sb_init(&b);
    snprintf(url, sizeof url, "%s/webdl/myitem?id=%lld&bypass_cache=true", g_api_base, id);
    int status = cred_get(PROV_TORBOX, key, sizeof key) ? 401 :
                 net_request_within("GET", url, key, NULL, 8000, &b, err, sizeof err);
    const char *item = json_find(b.data, "data");
    sb_puts(result, "{\"ok\":true");
    if (status == 200 && json_bool(json_find(b.data, "success")) == 1 && web_ready(item, id, key)) {
        // Only return the inventory. No generated URL or credentials.
        sb_printf(result, ",\"data\":{\"id\":%lld,\"download_present\":true,\"name\":", id);
        char name[1024] = "";
        json_string(json_find(item, "name"), name, sizeof name);
        sb_json_str(result, name);
        sb_printf(result, ",\"size\":%lld,\"files\":[", json_num(json_find(item, "size"), -1));
        int first = 1;
        for (const char *f = json_array_first(json_find(item, "files")); f; f = json_array_next(f)) {
            long long fid = json_num(json_find(f, "id"), -1);
            if (fid < 0 || json_string(json_find(f, "name"), name, sizeof name) || !name[0]) continue;
            sb_printf(result, "%s{\"id\":%lld,\"size\":%lld,\"name\":", first ? "" : ",", fid, json_num(json_find(f, "size"), -1));
            sb_json_str(result, name);
            sb_puts(result, "}");
            first = 0;
        }
        sb_puts(result, "]}");
    } else if (status == 200 && json_num(json_find(item, "id"), -1) == id) {
        sb_printf(result, ",\"processing\":%s", json_bool(json_find(item, "download_finished")) == 1 ? "true" : "false");
    }
    sb_puts(result, "}");
    memset(key, 0, sizeof key);
    sb_free(&b);
}

int tb_check_key(const char *key, sbuf *user, char *err, size_t errlen) {
    sbuf b;
    sb_init(&b);
    int status = tb_get("user/me", key, &b, err, errlen);
    int rc = -1;
    if (status == 200 && b.data && json_bool(json_find(b.data, "success")) == 1) {
        const char *d = json_find(b.data, "data");
        char email[200] = "", expires[64] = "";
        json_string(json_find(d, "email"), email, sizeof email);
        json_string(json_find(d, "premium_expires_at"), expires, sizeof expires);
        sb_puts(user, "{\"name\":");
        sb_json_str(user, email);
        sb_printf(user, ",\"plan\":%lld,\"expires\":", json_int(json_find(d, "plan"), -1));
        sb_json_str(user, expires);
        sb_puts(user, "}");
        rc = 1;
    } else if (status) {
        api_error(&b, status, err, errlen);
        rc = key_rejected(status, &b) ? 0 : -1;
    }
    sb_free(&b);
    return rc;
}

int tb_request_link(const char *kind, long long item_id, long long file_id, char *url, size_t urllen, char *err,
                    size_t errlen) {
    char key[256];
    if (cred_get(PROV_TORBOX, key, sizeof key)) {
        snprintf(err, errlen, "not logged in to TorBox");
        return -1;
    }
    const char *idname = !strcmp(kind, "torrents") ? "torrent_id" : !strcmp(kind, "webdl") ? "web_id" : "usenet_id";
    char q[600], ekey[400];
    url_encode(key, ekey, sizeof ekey);
    if (file_id >= 0)
        snprintf(q, sizeof q, "%s/requestdl?token=%s&%s=%lld&file_id=%lld&redirect=false&zip_link=false", kind, ekey,
                 idname, item_id, file_id);
    else snprintf(q, sizeof q, "%s/requestdl?token=%s&%s=%lld&zip_link=true", kind, ekey, idname, item_id);
    sbuf b;
    sb_init(&b);
    int status = tb_get(q, key, &b, err, errlen);
    memset(key, 0, sizeof key), memset(ekey, 0, sizeof ekey), memset(q, 0, sizeof q);
    int rc = -1;
    if (status == 200 && b.data && json_bool(json_find(b.data, "success")) == 1 &&
        !json_string(json_find(b.data, "data"), url, urllen) && !strncmp(url, "http", 4))
        rc = 0;
    else if (status) {
        api_error(&b, status, err, errlen);
        plat_log("torbox requestdl (%s id=%lld file=%lld): HTTP %d %s", kind, item_id, file_id, status, err);
    }
    sb_free(&b);
    return rc;
}

// ---------- signing in with a device code ----------
// TorBox's device code flow: GET user/auth/device/start, then POST user/auth/device/token until the user has
// approved the code on torbox.app. The answer to the second call is the account's API key.

int tb_signin_start(sign_code *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    sbuf b;
    sb_init(&b);
    err[0] = 0;
    int status = tb_get("user/auth/device/start?app=DebridManager", NULL, &b, err, errlen);
    const char *d = b.data ? json_find(b.data, "data") : NULL;
    char verify[400] = "";
    int ok = status == 200 && d && json_bool(json_find(b.data, "success")) == 1 &&
             !json_string(json_find(d, "device_code"), c->device_code, sizeof c->device_code) &&
             !json_string(json_find(d, "code"), c->user_code, sizeof c->user_code) && c->device_code[0] &&
             c->user_code[0];
    if (ok) {
        // The page with the code already filled in, when TorBox's answer is its own page without the device code.
        json_string(json_find(d, "verification_url_complete"), verify, sizeof verify);
        safe_device_url(verify, "torbox.app tor.box", "https://tor.box/link", c->device_code, c->verify, sizeof c->verify);
        c->expires_in = json_num(json_find(d, "expires_in"), 600);
        c->interval = (int)json_num(json_find(d, "interval"), 5);
    }
    sb_free(&b);
    if (ok) return 0;
    memset(c, 0, sizeof *c);
    if (!status) snprintf(err, errlen, "could not reach TorBox (check the console's internet connection)");
    else if (status == 429) snprintf(err, errlen, "TorBox is busy: try again in a minute");
    else snprintf(err, errlen, "TorBox could not start the sign-in: try again");
    plat_log("sign-in: TorBox gave no code (HTTP %d)", status);
    return -1;
}

int tb_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen) {
    sbuf b, req;
    sb_init(&b);
    sb_init(&req);
    sb_puts(&req, "{\"device_code\":");
    sb_json_str(&req, c->device_code);
    sb_puts(&req, "}");
    char url[2048];
    snprintf(url, sizeof url, "%s/user/auth/device/token", g_api_base);
    err[0] = 0;
    int status = net_json(url, req.data, &b, err, errlen);
    if (req.data) memset(req.data, 0, req.len); // it holds the device code
    sb_free(&req);
    int r = POLL_ERROR;
    char error[64] = "";
    if (!status) r = POLL_NETWORK;
    else {
        if (b.data) json_string(json_find(b.data, "error"), error, sizeof error);
        for (char *e = error; *e; e++) *e = (char)tolower((unsigned char)*e); // TorBox's codes are upper case
        const char *d = b.data ? json_find(b.data, "data") : NULL;
        if (status == 200 && json_bool(json_find(b.data, "success")) == 1 && !error[0]) {
            // Where the key sits in "data" is not documented: a string, or an object with a token field.
            static const char *const fields[] = {"access_token", "token", "api_key", "apikey", "key"};
            int have = d && *d == '"' && !json_string(d, key, keylen) && key[0];
            for (unsigned i = 0; d && *d == '{' && !have && i < sizeof fields / sizeof *fields; i++)
                have = !json_string(json_find(d, fields[i]), key, keylen) && key[0];
            if (have) r = POLL_OK;
            else snprintf(err, errlen, "TorBox approved the sign-in, but its answer holds no key");
        } else if (status == 429) r = POLL_SLOW_DOWN;
        else if (status >= 500) r = POLL_NETWORK;
        else if (!strcmp(error, "device_code_not_used")) r = POLL_PENDING;
        else if (status == 404 || !strcmp(error, "item_not_found")) r = POLL_EXPIRED;
        else if (!strcmp(error, "device_code_used")) snprintf(err, errlen, "this code was already used: start again");
        else if (!strcmp(error, "access_denied")) r = POLL_DENIED;
        else snprintf(err, errlen, "TorBox stopped the sign-in: try again");
    }
    if (r != POLL_OK) memset(key, 0, keylen);
    sb_free(&b);
    return r;
}
