// Update check: asks GitLab for the newest release of APP_REPO (no key, no account data sent) and compares its tag
// with APP_VERSION. The answer is kept for 6 hours, so the check is one small call a few times a day.
#include "app.h"

#include <pthread.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define UPDATE_CACHE_MS (6ll * 3600 * 1000)

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_api[512], g_latest[64], g_url[512], g_name[200], g_published[32], g_err[200];
static title_release g_title; // the release's title package, from the same answer
static int64_t g_checked_ms;
static int g_checking;

void update_init(void) {
    const char *u = getenv("TORBOX_UPDATE_URL"); // host tests point this at tests/mock_torbox.py
    snprintf(g_api, sizeof g_api, "%s", u ? u : APP_RELEASES_API);
}

// Compares "v1.2.3" style versions: <0, 0, >0. Missing parts count as 0; anything after the numbers is ignored.
static int version_cmp(const char *a, const char *b) {
    if (*a == 'v' || *a == 'V') a++;
    if (*b == 'v' || *b == 'V') b++;
    for (int i = 0; i < 4; i++) {
        char *ea, *eb;
        long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
        if (ea == a) x = 0;
        if (eb == b) y = 0;
        if (x != y) return x < y ? -1 : 1;
        a = *ea == '.' ? ea + 1 : ea;
        b = *eb == '.' ? eb + 1 : eb;
    }
    return 0;
}

int update_version_cmp(const char *a, const char *b) { return version_cmp(a, b); }

// The checksum in a .sha256 file ("<64 hex>  PPSA83626.zip"), or a bare or "sha256:<64 hex>" one, as lower-case hex.
// 0 on success.
int sha256_text(const char *text, char hex[65]) {
    if (!text) return -1;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') text++;
    if (!strncasecmp(text, "sha256:", 7)) text += 7;
    for (int i = 0; i < 64; i++) {
        char c = text[i];
        if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return -1;
        hex[i] = c;
    }
    hex[64] = 0;
    return text[64] == 0 || text[64] == ' ' || text[64] == '\t' || text[64] == '\r' || text[64] == '\n' ? 0 : -1;
}

// The checksum of the file called name in a SHA256SUMS file ("<64 hex>  <name>" per line, "*" before the name for
// binary mode), as lower-case hex. 0 on success, -1 when no line is for that name or its checksum is malformed.
int sha256_for(const char *sums, const char *name, char hex[65]) {
    if (!sums || !name || !*name) return -1;
    size_t n = strlen(name);
    for (const char *line = sums; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 65) { // 64 hex, a space, a name
            const char *f = line + 64;
            if (*f == ' ' || *f == '\t') {
                while (f < line + len && (*f == ' ' || *f == '\t')) f++;
                if (f < line + len && *f == '*') f++;
                size_t flen = (size_t)(line + len - f);
                while (flen && f[flen - 1] == '\r') flen--;
                char first[66];
                memcpy(first, line, 64);
                first[64] = ' ';
                first[65] = 0;
                if (flen == n && !memcmp(f, name, n)) return sha256_text(first, hex);
            }
        }
        if (!end) break;
        line = end + 1;
    }
    return -1;
}

// Reads the title package's assets out of the release's "assets": {"links": [...]}. GitLab gives a name and an address
// for each (direct_asset_url answers with a redirect to the file, which the download follows) and no size or digest, so
// the package's checksum is the content of its .sha256 asset (or its line in SHA256SUMS, when there is none).
static void read_title_assets(const char *release, title_release *t) {
    memset(t, 0, sizeof *t);
    const char *links = json_find(json_find(release, "assets"), "links");
    for (const char *a = json_array_first(links); a; a = json_array_next(a)) {
        char name[128] = "", url[512] = "";
        json_string(json_find(a, "name"), name, sizeof name);
        if (json_string(json_find(a, "direct_asset_url"), url, sizeof url) || !url[0])
            json_string(json_find(a, "url"), url, sizeof url);
        if (!strcmp(name, APP_TITLE_ID ".zip")) {
            t->has_zip = 1;
            snprintf(t->zip_url, sizeof t->zip_url, "%s", url);
        } else if (!strcmp(name, APP_TITLE_ID ".zip.sha256")) snprintf(t->sha_url, sizeof t->sha_url, "%s", url);
        else if (!strcmp(name, "SHA256SUMS")) snprintf(t->sums_url, sizeof t->sums_url, "%s", url);
    }
}

static int is_array(const char *s) {
    while (s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) s++;
    return s && *s == '[';
}

static void check_now(void) {
    sbuf b;
    sb_init(&b);
    char err[200] = "", tag[64] = "", url[512] = "", name[200] = "", published[32] = "";
    title_release title;
    memset(&title, 0, sizeof title);
    int status = net_request("GET", g_api, NULL, NULL, &b, NULL, err, sizeof err);
    const char *rel = NULL;
    if (status == 200 && b.data) // newest first; a release dated in the future ("upcoming") is not out yet
        for (const char *r = json_array_first(b.data); r; r = json_array_next(r))
            if (json_bool(json_find(r, "upcoming_release")) != 1) { rel = r; break; }
    if (status == 200 && rel && !json_string(json_find(rel, "tag_name"), tag, sizeof tag) && tag[0]) {
        json_string(json_find(rel, "name"), name, sizeof name);
        json_string(json_find(rel, "released_at"), published, sizeof published);
        snprintf(url, sizeof url, "%s/%s/-/releases/%s", APP_GITLAB, APP_REPO, tag);
        read_title_assets(rel, &title);
        err[0] = 0;
    } else if (status == 200 && !rel && is_array(b.data)) snprintf(err, sizeof err, "no release published yet");
    else if (status == 200) snprintf(err, sizeof err, "GitLab's answer could not be read");
    else if (status == 404) snprintf(err, sizeof err, "GitLab does not have this project's releases");
    else if (status == 403 || status == 429) snprintf(err, sizeof err, "GitLab refused for now (rate limit), try later");
    else if (status) snprintf(err, sizeof err, "GitLab answered HTTP %d", status);
    else if (!err[0]) snprintf(err, sizeof err, "could not reach GitLab");
    sb_free(&b);
    pthread_mutex_lock(&g_lock);
    if (tag[0]) {
        snprintf(g_latest, sizeof g_latest, "%s", tag);
        snprintf(g_url, sizeof g_url, "%s", url);
        snprintf(g_name, sizeof g_name, "%s", name);
        snprintf(g_published, sizeof g_published, "%s", published);
        g_title = title;
    }
    snprintf(g_err, sizeof g_err, "%s", err);
    g_checked_ms = plat_now_ms();
    pthread_mutex_unlock(&g_lock);
    if (err[0]) plat_log("update check: %s", err);
    else plat_log("update check: latest release %s (running %s)", tag, APP_VERSION);
}

// Asks GitLab when the answer is stale (or fresh is set); one check at a time.
static void refresh(int fresh) {
    pthread_mutex_lock(&g_lock);
    int stale = !g_checked_ms || fresh || plat_now_ms() - g_checked_ms >= UPDATE_CACHE_MS;
    int run = stale && !g_checking;
    if (run) g_checking = 1;
    pthread_mutex_unlock(&g_lock);
    if (run) {
        check_now();
        pthread_mutex_lock(&g_lock);
        g_checking = 0;
        pthread_mutex_unlock(&g_lock);
    }
}

void update_title_release(title_release *out, int fresh) {
    if (fresh >= 0) refresh(fresh); // -1: only what was fetched before
    pthread_mutex_lock(&g_lock);
    *out = g_title;
    snprintf(out->tag, sizeof out->tag, "%s", g_latest);
    snprintf(out->error, sizeof out->error, "%s", g_err);
    out->checked = g_checked_ms != 0;
    pthread_mutex_unlock(&g_lock);
}

void update_json(sbuf *out, int fresh) {
    refresh(fresh);
    pthread_mutex_lock(&g_lock);
    int newer = g_latest[0] && version_cmp(g_latest, APP_VERSION) > 0;
    sb_printf(out, "{\"ok\":true,\"current\":\"%s\",\"latest\":", APP_VERSION);
    sb_json_str(out, g_latest);
    sb_printf(out, ",\"newer\":%s,\"url\":", newer ? "true" : "false");
    sb_json_str(out, g_url);
    sb_puts(out, ",\"name\":");
    sb_json_str(out, g_name);
    sb_puts(out, ",\"published\":");
    sb_json_str(out, g_published);
    sb_puts(out, ",\"error\":");
    sb_json_str(out, g_err);
    sb_printf(out, ",\"checked_ago_s\":%lld}", g_checked_ms ? (long long)((plat_now_ms() - g_checked_ms) / 1000) : -1);
    pthread_mutex_unlock(&g_lock);
}

/* Payload manager API, following Haul's self-update flow. The manager validates the catalog checksum. */
static pthread_mutex_t g_install_lock = PTHREAD_MUTEX_INITIALIZER;

static size_t manager_write(char *data, size_t size, size_t count, void *arg) {
    size_t n = size * count;
    return sb_add(arg, data, n) ? 0 : n;
}

static int manager_call(const char *method, const char *path, sbuf *reply, char *err, size_t errlen) {
    int port = 8084;
#ifndef __PROSPERO__
    const char *override = getenv("DEBRID_MANAGER_PORT");
    if (override && atoi(override) > 0 && atoi(override) < 65536) port = atoi(override);
#endif
    char url[512];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/api/v1/%s", port, path);
    CURL *c = curl_easy_init();
    if (!c) { snprintf(err, errlen, "could not contact the payload manager"); return -1; }
    sb_free(reply); sb_init(reply);
    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "X-PLDMGR-Request: 1");
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 3L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 120L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, manager_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, reply);
    if (!strcmp(method, "POST")) { curl_easy_setopt(c, CURLOPT_POST, 1L); curl_easy_setopt(c, CURLOPT_POSTFIELDS, ""); }
    CURLcode rc = curl_easy_perform(c);
    long status = 0; curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers); curl_easy_cleanup(c);
    if (rc != CURLE_OK || !reply->data) { snprintf(err, errlen, "the payload manager isn't answering"); return -1; }
    if (status != 200 || json_bool(json_find(reply->data, "ok")) != 1) {
        char message[180] = "";
        json_string(json_find(reply->data, "message"), message, sizeof message);
        snprintf(err, errlen, "payload manager: %s", message[0] ? message : "request failed");
        return -1;
    }
    return 0;
}

static void *launch_update(void *arg) {
    char *slot = arg, encoded[400], path[450], err[256] = "";
    sbuf reply; sb_init(&reply);
    plat_sleep_ms(1000);
    if (dl_busy() || stream_busy() || iq_busy()) plat_log("update: launch cancelled because a download or install started");
    else {
        url_encode(slot, encoded, sizeof encoded);
        snprintf(path, sizeof path, "launch?slot=%s", encoded);
        if (manager_call("POST", path, &reply, err, sizeof err)) plat_log("update: launch failed: %s", err);
    }
    sb_free(&reply); free(slot);
    return NULL;
}

int update_install(char *version, size_t version_len, char *err, size_t errlen) {
    if (pthread_mutex_trylock(&g_install_lock)) { snprintf(err, errlen, "an update is already in progress"); return -1; }
    sbuf reply; sb_init(&reply);
    int rc = -1;
    char slot[128] = "", encoded[400], path[450], reason[64] = "";
    if (dl_busy() || stream_busy() || iq_busy()) { snprintf(err, errlen, "wait for downloads and installs to finish before updating"); goto done; }
    if (manager_call("GET", "info", &reply, err, errlen)) goto done;
    if (json_int(json_find(reply.data, "api"), 0) < 1 || json_bool(json_find(reply.data, "enabled")) != 1) {
        snprintf(err, errlen, "enable the payload manager API and use version 1 or newer"); goto done;
    }
    if (manager_call("GET", "status?id=debrid-manager&refresh=1", &reply, err, errlen)) goto done;
    const char *items = json_find(reply.data, "slots");
    for (const char *it = json_array_first(items); it; it = json_array_next(it)) {
        if (json_bool(json_find(it, "updatable")) != 1) {
            char current_reason[64] = "";
            json_string(json_find(it, "reason"), current_reason, sizeof current_reason);
            if (!reason[0] || strcmp(current_reason, "local_slot"))
                snprintf(reason, sizeof reason, "%s", current_reason);
            continue;
        }
        if (json_bool(json_find(it, "stale")) == 1) { snprintf(err, errlen, "the payload manager catalog is stale; try again later"); goto done; }
        json_string(json_find(it, "slot"), slot, sizeof slot);
        break;
    }
    if (!slot[0]) {
        if (!strcmp(reason, "local_slot"))
            snprintf(err, errlen, "this copy was uploaded locally. Install Debrid Manager from its catalog in Payload Manager to enable updates");
        else if (!strcmp(reason, "source_removed"))
            snprintf(err, errlen, "the Payload Manager source was removed; add it again and install Debrid Manager from it");
        else if (!strcmp(reason, "not_in_catalog"))
            snprintf(err, errlen, "the installed copy is no longer listed in its Payload Manager source");
        else
            snprintf(err, errlen, "no updatable copy found; install Debrid Manager from its catalog in Payload Manager");
        goto done;
    }
    url_encode(slot, encoded, sizeof encoded);
    snprintf(path, sizeof path, "update?slot=%s", encoded);
    if (manager_call("POST", path, &reply, err, errlen)) goto done;
    if (json_string(json_find(reply.data, "slot"), slot, sizeof slot) ||
        json_string(json_find(reply.data, "version"), version, version_len) || version_cmp(version, APP_VERSION) <= 0) {
        snprintf(err, errlen, "the payload manager hasn't seen the new version yet; try again later"); goto done;
    }
    char *arg = strdup(slot);
    if (!arg || plat_start_thread(launch_update, arg)) { free(arg); snprintf(err, errlen, "could not start the new version"); goto done; }
    rc = 0;
done:
    sb_free(&reply); pthread_mutex_unlock(&g_install_lock); return rc;
}
