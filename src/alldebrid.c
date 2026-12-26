// AllDebrid API client (https://docs.alldebrid.com), with the account's key as Bearer.
//
// The key comes from a sign-in with a PIN. AllDebrid answers {"status":"success","data":{...}} or
// {"status":"error","error":{"code":"...","message":"..."}}, both with HTTP 200, also for a key it does not know: what counts
// is what the answer says, never its HTTP status. The codes are turned into readable text.
//
// It takes 12 calls a second and 600 a minute. All calls of the app share one queue that stays below both, and an answer that says
// "too many" (HTTP 429 or 503) holds all of them back.
#include "app.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AD_GAP_MS 120        // between two calls: 8.3 a second, 500 a minute
#define AD_TRIES 4           // of a call that is answered with "too many"
#define AD_LONGEST_QUEUE_MS 60000 // a turn further away than this means that the console's clock was set back
#define AD_PIN_PAGE "https://alldebrid.com/pin/"

static char g_base[256];
static pthread_mutex_t g_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t g_next_ms; // when the next call may go, under g_rate_lock

void ad_init(void) {
    const char *base = getenv("AD_API_BASE"); // host tests point this at tests/mock_torbox.py
    snprintf(g_base, sizeof g_base, "%s", base ? base : "https://api.alldebrid.com");
}

// ---------- what an error means ----------

static const char *code_text(const char *code) {
    static const char *const table[][2] = {
        {"AUTH_MISSING_APIKEY", "AllDebrid: sign in again"},
        {"AUTH_BAD_APIKEY", "AllDebrid: sign in again"},
        {"AUTH_BLOCKED", "AllDebrid wants you to confirm this new location. Open the e-mail it sent you, then try again."},
        {"AUTH_USER_BANNED", "AllDebrid has blocked this account."},
        {"ACCOUNT_INVALID", "AllDebrid does not allow this for your account"},
        {"NO_SERVER", "AllDebrid does not allow this connection (VPN or server)"},
        {"MAGNET_NO_SERVER", "AllDebrid does not allow this connection (VPN or server)"},
        {"MUST_BE_PREMIUM", "This needs a premium AllDebrid account"},
        {"MAGNET_MUST_BE_PREMIUM", "This needs a premium AllDebrid account"},
        {"FREE_TRIAL_LIMIT_REACHED", "AllDebrid's free trial is used up (7 days or 25 GB), or does not include this host"},
        {"MAINTENANCE", "AllDebrid is being maintained: try again later"},
        {"GENERIC", "AllDebrid had an error: try again"},
        {"404", "AllDebrid does not know this request"},
        {"LINK_IS_MISSING", "AllDebrid got no link"},
        {"BAD_LINK", "AllDebrid does not accept this link"},
        {"LINK_HOST_NOT_SUPPORTED", "AllDebrid does not support this host"},
        {"LINK_NOT_SUPPORTED", "AllDebrid does not support this link"},
        {"LINK_DOWN", "This file is no longer available on its host"},
        {"LINK_PASS_PROTECTED", "This link is protected with a password"},
        {"LINK_HOST_UNAVAILABLE", "This file's host is not available right now: try again later"},
        {"LINK_TOO_MANY_DOWNLOADS", "Too many downloads from this host at once: try again when one has finished"},
        {"LINK_HOST_FULL", "AllDebrid has no room for this host right now: try again later"},
        {"LINK_HOST_LIMIT_REACHED", "You have reached AllDebrid's download limit for this host"},
        {"LINK_TEMPORARY_UNAVAILABLE", "This file is not available on its host right now: try again later"},
        {"LINK_ERROR", "AllDebrid could not unlock this link"},
        {"DELAYED_INVALID_ID", "AllDebrid no longer prepares this file: try again"},
        {"DOWNLOAD_FAILED", "AllDebrid could not download this file"},
        {"MAGNET_INVALID_ID", "AllDebrid no longer has this torrent"},
    };
    for (unsigned i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(code, table[i][0])) return table[i][1];
    return NULL;
}

// Only this is a refused sign-in. A blocked account or a new location is not: signing in again would not help.
static int key_rejected(const char *code) { return !strcmp(code, "AUTH_BAD_APIKEY") || !strcmp(code, "AUTH_MISSING_APIKEY"); }

// Copies the string field key of obj into out ("" when it is missing). Returns 1 when it is there and not empty.
static int field(const char *obj, const char *key, char *out, size_t len) {
    out[0] = 0;
    return obj && !json_string(json_find(obj, key), out, len) && out[0];
}

// ---------- calls ----------

// Waits for this call's turn. The turn is taken under the lock and waited for without it: calls line up AD_GAP_MS apart, and no
// thread holds the lock while it sleeps.
static void take_turn(void) {
    pthread_mutex_lock(&g_rate_lock);
    const int64_t now = plat_now_ms();
    if (g_next_ms < now || g_next_ms > now + AD_LONGEST_QUEUE_MS) g_next_ms = now;
    const int64_t mine = g_next_ms;
    g_next_ms += AD_GAP_MS;
    pthread_mutex_unlock(&g_rate_lock);
    if (mine > now) plat_sleep_ms((int)(mine - now));
}

// No call that has not got its turn yet goes within the next ms.
static void hold_back(int ms) {
    pthread_mutex_lock(&g_rate_lock);
    const int64_t until = plat_now_ms() + ms;
    if (g_next_ms < until) g_next_ms = until;
    pthread_mutex_unlock(&g_rate_lock);
}

static void wipe(sbuf *b) { // an answer that may hold a key
    if (b->data) memset(b->data, 0, b->cap);
    sb_free(b);
}

// One call. key NULL: one that needs no account. Returns 200 when the answer is a success (body holds it: its "data" is what
// ad_data() gives), 401 when AllDebrid rejects the key itself, 400 for any other error it names (code and err are set), 0 when
// there is no answer, and else what the HTTP status says (502 for an answer that is not AllDebrid's).
static int ask(const char *method, const char *path, const char *form, const char *key, sbuf *body, char *code, size_t codelen, char *err,
               size_t errlen) {
    char url[512], word[16], message[200];
    snprintf(url, sizeof url, "%s%s", g_base, path);
    code[0] = err[0] = 0;
    int status = 0;
    for (int tried = 1;; tried++) {
        take_turn();
        body->len = 0;
        if (body->data) body->data[0] = 0;
        status = net_request(method, url, key, form, body, NULL, err, errlen);
        if ((status != 429 && status != 503) || tried == AD_TRIES) break;
        plat_log("AllDebrid is busy (HTTP %d): waiting", status);
        hold_back(1000 << (tried - 1));
    }
    if (!status) return 0; // err says why
    field(body->data, "status", word, sizeof word);
    if (!strcmp(word, "success") && json_find(body->data, "data")) return 200;
    const char *e = !strcmp(word, "error") ? json_find(body->data, "error") : NULL;
    if (field(e, "code", code, codelen)) {
        const char *text = code_text(code);
        field(e, "message", message, sizeof message);
        if (text) snprintf(err, errlen, "%s", text);
        else snprintf(err, errlen, "AllDebrid: %s (%s)", message[0] ? message : "error", code);
        return key_rejected(code) ? 401 : 400;
    }
    if (status == 429 || status == 503) snprintf(err, errlen, "AllDebrid is busy: try again in a minute");
    else if (status == 200) snprintf(err, errlen, "AllDebrid gave an answer this app does not understand");
    else snprintf(err, errlen, "AllDebrid answered HTTP %d", status);
    return status == 200 ? 502 : status;
}

static const char *ad_data(const sbuf *body) { return json_find(body->data, "data"); }

// ---------- the account ----------

int ad_check_key(const char *key, sbuf *user, char *err, size_t errlen) {
    sbuf b;
    sb_init(&b);
    char code[64], name[128];
    const int status = ask("GET", "/v4/user", NULL, key, &b, code, sizeof code, err, errlen);
    const char *u = status == 200 ? json_find(ad_data(&b), "user") : NULL;
    int rc = status == 401 ? 0 : -1;
    if (field(u, "username", name, sizeof name) || field(u, "email", name, sizeof name)) {
        sb_puts(user, "{\"name\":");
        sb_json_str(user, name);
        sb_printf(user, ",\"premium\":%s,\"trial\":%s,\"premium_until\":%lld}", json_bool(json_find(u, "isPremium")) == 1 ? "true" : "false",
                  json_bool(json_find(u, "isTrial")) == 1 ? "true" : "false", json_num(json_find(u, "premiumUntil"), 0));
        rc = 1;
    } else if (!err[0]) snprintf(err, errlen, "AllDebrid gave an answer this app does not understand");
    sb_free(&b);
    return rc;
}

// ---------- signing in with a PIN ----------
// GET /v4.1/pin/get gives a PIN of a few characters, AllDebrid's page with the PIN filled in, and "check": the secret that goes with
// the PIN. The user opens the page (the QR code) and confirms; POST /v4/pin/check then hands out the key. No client ID is needed.

int ad_signin_start(sign_code *c, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    sbuf b;
    sb_init(&b);
    char code[64], page[400];
    const int status = ask("GET", "/v4.1/pin/get", NULL, NULL, &b, code, sizeof code, err, errlen);
    const char *d = status == 200 ? ad_data(&b) : NULL;
    const int ok = field(d, "check", c->device_code, sizeof c->device_code) && field(d, "pin", c->user_code, sizeof c->user_code);
    if (ok) {
        field(d, "user_url", page, sizeof page);
        safe_device_url(page, "alldebrid.com www.alldebrid.com", AD_PIN_PAGE, c->device_code, c->verify, sizeof c->verify);
        c->expires_in = json_num(json_find(d, "expires_in"), 600);
        c->interval = 5;
    }
    wipe(&b);
    if (ok) return 0;
    memset(c, 0, sizeof *c);
    if (!status) snprintf(err, errlen, "could not reach AllDebrid (check the console's internet connection)");
    else if (!err[0]) snprintf(err, errlen, "AllDebrid could not start the sign-in: try again");
    plat_log("sign-in: AllDebrid gave no PIN (%d %s)", status, code);
    return -1;
}

int ad_signin_poll(const sign_code *c, char *key, size_t keylen, char *err, size_t errlen) {
    char form[sizeof c->device_code * 3 + sizeof c->user_code * 3 + 16], code[64];
    snprintf(form, sizeof form, "check=");
    url_encode(c->device_code, form + strlen(form), sizeof c->device_code * 3);
    snprintf(form + strlen(form), sizeof form - strlen(form), "&pin=");
    url_encode(c->user_code, form + strlen(form), sizeof form - strlen(form));
    sbuf b;
    sb_init(&b);
    const int status = ask("POST", "/v4/pin/check", form, NULL, &b, code, sizeof code, err, errlen);
    memset(form, 0, sizeof form); // it holds the secret
    const char *d = status == 200 ? ad_data(&b) : NULL;
    int r = POLL_ERROR; // err says why
    if (d && json_bool(json_find(d, "activated")) == 1) {
        if (field(d, "apikey", key, keylen)) r = POLL_OK;
        else snprintf(err, errlen, "AllDebrid approved the sign-in, but its answer holds no key");
    } else if (d) r = POLL_PENDING;
    else if (!strcmp(code, "PIN_EXPIRED") || !strcmp(code, "PIN_INVALID")) r = POLL_EXPIRED;
    else if (status == 429) r = POLL_SLOW_DOWN;
    else if (!status || status >= 500 || !strcmp(code, "MAINTENANCE") || !strcmp(code, "GENERIC")) r = POLL_NETWORK; // it may pass
    if (r != POLL_OK) memset(key, 0, keylen);
    wipe(&b);
    return r;
}
