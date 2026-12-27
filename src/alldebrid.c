// AllDebrid API client (https://docs.alldebrid.com), with the account's key as Bearer.
//
// The key comes from a sign-in with a PIN. AllDebrid answers {"status":"success","data":{...}} or
// {"status":"error","error":{"code":"...","message":"..."}}, both with HTTP 200, also for a key it does not know: what counts
// is what the answer says, never its HTTP status. The codes are turned into readable text.
//
// It takes 12 calls a second and 600 a minute. All calls of the app share one queue that stays below both, and an answer that says
// "too many" (HTTP 429 or 503) holds all of them back.
//
// The library: /v4.1/magnet/status gives all torrents at once, but not what is in them: /v4/magnet/files does that, for 50 at a time.
// /v4/user/links gives the saved links. What was read last is kept in memory, so that the pages after the first and the files of a
// torrent, which do not change once it is ready, are not asked for again.
//
// A link of either becomes a direct one with /v4/link/unlock when a download or an install starts, never before. Some links AllDebrid
// has to prepare first: then it gives a number instead, which /v4/link/delayed is asked about until the link is there. Direct links are
// never stored or logged.
#include "app.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AD_GAP_MS 120        // between two calls: 8.3 a second, 500 a minute
#define AD_TRIES 4           // of a call that is answered with "too many"
#define AD_LONGEST_QUEUE_MS 60000 // a turn further away than this means that the console's clock was set back
#define AD_PIN_PAGE "https://alldebrid.com/pin/"
#define NOT_LOGGED_IN "not logged in to AllDebrid"
#define AD_IDS 50            // torrents in one call for files
#define AD_MAX_FILES 1000    // torrents whose files are kept: as many as an AllDebrid account can hold
#define AD_FILES_BUDGET_MS 10000 // a list waits this long for files (the app gives up after 20 s); the rest come with the next one
#define AD_MAX_DEPTH 32      // levels of a torrent's tree
#define AD_UPLOAD_S 15       // adding a torrent takes this long at most: the app gives up after 20
#define AD_DELAYED_MS 5000   // between two questions about a link that is being prepared: AllDebrid asks for at least this

static char g_base[256];
static pthread_mutex_t g_rate_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t g_next_ms; // when the next call may go, under g_rate_lock

void ad_init(void) {
    const char *base = getenv("AD_API_BASE"); // host tests point this at tests/mock_torbox.py
    snprintf(g_base, sizeof g_base, "%s", base ? base : "https://api.alldebrid.com");
}

// ---------- what an error means ----------

// final: asking again within the next minutes cannot help. The player has to do something first, or the file is gone.
typedef struct {
    const char *code, *text;
    int final;
} ad_code;

static const ad_code *find_code(const char *code) {
    static const ad_code table[] = {
        {"AUTH_MISSING_APIKEY", "AllDebrid: sign in again", 1},
        {"AUTH_BAD_APIKEY", "AllDebrid: sign in again", 1},
        {"AUTH_BLOCKED", "AllDebrid wants you to confirm this new location. Open the e-mail it sent you, then try again.", 1},
        {"AUTH_USER_BANNED", "AllDebrid has blocked this account.", 1},
        {"ACCOUNT_INVALID", "AllDebrid does not allow this for your account", 1},
        {"NO_SERVER", "AllDebrid does not allow this connection (VPN or server)", 1},
        {"MAGNET_NO_SERVER", "AllDebrid does not allow this connection (VPN or server)", 1},
        {"MUST_BE_PREMIUM", "This needs a premium AllDebrid account", 1},
        {"MAGNET_MUST_BE_PREMIUM", "This needs a premium AllDebrid account", 1},
        {"FREE_TRIAL_LIMIT_REACHED", "AllDebrid's free trial is used up (7 days or 25 GB), or does not include this host", 1},
        {"MAINTENANCE", "AllDebrid is being maintained: try again later", 0},
        {"GENERIC", "AllDebrid had an error: try again", 0},
        {"404", "AllDebrid does not know this request", 1},
        {"LINK_IS_MISSING", "AllDebrid got no link", 1},
        {"BAD_LINK", "AllDebrid does not accept this link", 1},
        {"LINK_HOST_NOT_SUPPORTED", "AllDebrid does not support this host", 1},
        {"LINK_NOT_SUPPORTED", "AllDebrid does not support this link", 1},
        {"LINK_DOWN", "This file is no longer available on its host", 1},
        {"LINK_PASS_PROTECTED", "This link is protected with a password", 1},
        {"LINK_HOST_UNAVAILABLE", "This file's host is not available right now: try again later", 0},
        {"LINK_TOO_MANY_DOWNLOADS", "Too many downloads from this host at once: try again when one has finished", 0},
        {"LINK_HOST_FULL", "AllDebrid has no room for this host right now: try again later", 0},
        {"LINK_HOST_LIMIT_REACHED", "You have reached AllDebrid's download limit for this host", 1},
        {"LINK_TEMPORARY_UNAVAILABLE", "This file is not available on its host right now: try again later", 0},
        {"LINK_ERROR", "AllDebrid could not unlock this link", 0},
        {"DELAYED_INVALID_ID", "AllDebrid no longer prepares this file: try again", 0},
        {"DOWNLOAD_FAILED", "AllDebrid could not download this file", 0},
        {"MAGNET_INVALID_ID", "AllDebrid no longer has this torrent", 1},
        {"MAGNET_NO_URI", "AllDebrid got no magnet", 1},
        {"MAGNET_INVALID_URI", "AllDebrid does not accept this magnet", 1},
        {"MAGNET_TOO_MANY_ACTIVE", "AllDebrid is already working on 30 torrents, the most it takes: wait until one is ready", 1},
        {"MAGNET_TOO_MANY", "Your AllDebrid account is full (1,000 torrents): delete some on alldebrid.com first", 1},
        {"MAGNET_TOO_LARGE", "This torrent is too large for AllDebrid (1 TB at most)", 1},
        {"MAGNET_MAGNET_TOO_BIG", "This torrent is too large for AllDebrid (1 TB at most)", 1},
        {"MAGNET_UPLOAD_FAILED", "AllDebrid could not add this torrent: try again", 0},
        {"MAGNET_INTERNAL_ERROR", "AllDebrid had an error: try again", 0},
    };
    for (unsigned i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(code, table[i].code)) return &table[i];
    return NULL;
}

// Only this is a refused sign-in. A blocked account or a new location is not: signing in again would not help.
static int key_rejected(const char *code) { return !strcmp(code, "AUTH_BAD_APIKEY") || !strcmp(code, "AUTH_MISSING_APIKEY"); }

// Something is wrong at AllDebrid itself, not with what was asked: it may be over in a moment.
static int own_trouble(const char *code) { return !strcmp(code, "MAINTENANCE") || !strcmp(code, "GENERIC"); }

// Copies the string field key of obj into out ("" when it is missing). Returns 1 when it is there and not empty.
static int field(const char *obj, const char *key, char *out, size_t len) {
    out[0] = 0;
    return obj && !json_string(json_find(obj, key), out, len) && out[0];
}

// Reads an error object of AllDebrid's: its code, and what to tell the player. 0 when it is none.
static int read_error(const char *e, char *code, size_t codelen, char *err, size_t errlen) {
    if (!field(e, "code", code, codelen)) return 0;
    char message[200];
    const ad_code *known = find_code(code);
    field(e, "message", message, sizeof message);
    if (known) snprintf(err, errlen, "%s", known->text);
    else snprintf(err, errlen, "AllDebrid: %s (%s)", message[0] ? message : "error", code);
    return 1;
}

// ---------- calls ----------

// Waits for this call's turn. The turn is taken under the lock and waited for without it: calls line up AD_GAP_MS apart, and no
// thread holds the lock while it sleeps. -1 at once when the turn would come after until (0: no limit).
static int take_turn(int64_t until) {
    pthread_mutex_lock(&g_rate_lock);
    const int64_t now = plat_now_ms();
    if (g_next_ms < now || g_next_ms > now + AD_LONGEST_QUEUE_MS) g_next_ms = now;
    const int64_t mine = g_next_ms;
    const int late = until && mine >= until;
    if (!late) g_next_ms += AD_GAP_MS;
    pthread_mutex_unlock(&g_rate_lock);
    if (late) return -1;
    if (mine > now) plat_sleep_ms((int)(mine - now));
    return 0;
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

// One call. key NULL: one that needs no account. until: when its answer is of no use any more (0: no limit). Returns 200 when the
// answer is a success (body holds it: its "data" is what ad_data() gives), 401 when AllDebrid rejects the key itself, 400 for any
// other error it names (code and err are set), 0 when there is no answer, and else what the HTTP status says (502 for an answer that
// is not AllDebrid's).
static int ask(const char *method, const char *path, const char *form, const char *key, int64_t until, sbuf *body, char *code,
               size_t codelen, char *err, size_t errlen) {
    char url[512], word[16];
    snprintf(url, sizeof url, "%s%s", g_base, path);
    code[0] = err[0] = 0;
    int status = 0;
    for (int tried = 1;; tried++) {
        if (take_turn(until)) break;
        const int64_t left = until ? until - plat_now_ms() : 60000;
        body->len = 0;
        if (body->data) body->data[0] = 0;
        status = net_request_within(method, url, key, form, left > 60000 ? 60000 : left < 1000 ? 1000 : (long)left, body, err, errlen);
        if ((status != 429 && status != 503) || tried == AD_TRIES) break;
        plat_log("AllDebrid is busy (HTTP %d): waiting", status);
        hold_back(1000 << (tried - 1));
    }
    if (!status) {
        if (!err[0]) snprintf(err, errlen, "AllDebrid is busy: try again in a minute"); // its turn did not come
        return 0;
    }
    field(body->data, "status", word, sizeof word);
    if (!strcmp(word, "success") && json_find(body->data, "data")) return 200;
    const char *e = !strcmp(word, "error") ? json_find(body->data, "error") : NULL;
    if (read_error(e, code, codelen, err, errlen)) return key_rejected(code) ? 401 : 400;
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
    const int status = ask("GET", "/v4/user", NULL, key, 0, &b, code, sizeof code, err, errlen);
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

// The account's key; 0 when there is one.
static int stored_key(char *key, size_t len, char *err, size_t errlen) {
    if (!cred_get(PROV_AD, key, len)) return 0;
    snprintf(err, errlen, NOT_LOGGED_IN);
    return -1;
}

// ask() for the account that is signed in: 401 also when there is none.
static int ad_call(const char *method, const char *path, const char *form, int64_t until, sbuf *body, char *code, size_t codelen, char *err,
                   size_t errlen) {
    char key[256];
    code[0] = 0;
    if (stored_key(key, sizeof key, err, errlen)) return 401;
    const int status = ask(method, path, form, key, until, body, code, codelen, err, errlen);
    if (status == 401) accounts_refused(PROV_AD, key);
    memset(key, 0, sizeof key);
    return status;
}

// ---------- the library ----------

typedef struct {
    long long id, added; // id: a torrent's, 0 for a saved link
    int at;              // its place in AllDebrid's answer
    char *json;          // the entry for the app, without its last brace: a torrent's files come from g_files
} entry;
typedef struct {
    int n;
    entry *e;
} library;
typedef struct {
    long long id;
    char *json; // the files as a JSON array; NULL: AllDebrid was asked and gave none
} contents;

enum { MAGNETS, LINKS, LISTS };
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER; // never held during a call
static int g_gen;                // grows when the account changes: an answer that belongs to the one before is dropped
static library *g_list[LISTS];   // the list page 1 gave last, newest first
static contents g_files[AD_MAX_FILES];
static int g_nfiles;

static void free_library(library *l) {
    if (!l) return;
    for (int i = 0; i < l->n; i++) free(l->e[i].json);
    free(l->e);
    free(l);
}

void ad_forget(void) {
    pthread_mutex_lock(&g_lock);
    g_gen++;
    for (int i = 0; i < LISTS; i++) free_library(g_list[i]), g_list[i] = NULL;
    for (int i = 0; i < g_nfiles; i++) free(g_files[i].json);
    g_nfiles = 0;
    pthread_mutex_unlock(&g_lock);
}

static int generation(void) {
    pthread_mutex_lock(&g_lock);
    const int gen = g_gen;
    pthread_mutex_unlock(&g_lock);
    return gen;
}

static contents *files_locked(long long id) {
    for (int i = 0; i < g_nfiles; i++)
        if (g_files[i].id == id) return &g_files[i];
    return NULL;
}

// Keeps what AllDebrid said is in a torrent (json, which is taken over; NULL: nothing).
static void keep_files_locked(long long id, char *json) {
    contents *c = files_locked(id);
    if (!c && g_nfiles < AD_MAX_FILES) {
        c = &g_files[g_nfiles++];
        *c = (contents){id, NULL};
    }
    if (c && json) free(c->json), c->json = json;
    else free(json);
}

// ---------- what is in a torrent ----------

typedef struct {
    sbuf *out;
    int n;           // files so far
    char path[4096]; // of the entry that is read
} tree;

// AllDebrid's tree ({"n":name,"e":[...]} is a folder, {"n":name,"s":bytes,"l":link} a file) as one list. The names are given as they are
// ("..", too): the app shows them, and a download cleans them before it writes anything (dl_add). Only "/" is replaced, or a name
// would look like two.
static void add_files(const char *nodes, int level, size_t at, tree *t) {
    if (at + 2 >= sizeof t->path) return;
    for (const char *e = json_array_first(nodes); e; e = json_array_next(e)) {
        char *name = t->path + at, link[2048];
        if (!field(e, "n", name, sizeof t->path - at)) continue;
        for (char *p = name; *p; p++)
            if (*p == '/') *p = '_';
        const char *inside = json_find(e, "e");
        if (inside) {
            const size_t end = at + strlen(name);
            if (level >= AD_MAX_DEPTH || end + 2 >= sizeof t->path) continue;
            memcpy(t->path + end, "/", 2);
            add_files(inside, level + 1, end + 1, t);
        } else if (field(e, "l", link, sizeof link)) {
            sb_printf(t->out, "%s{\"id\":%d,\"path\":", t->n ? "," : "", t->n);
            sb_json_str(t->out, t->path);
            sb_printf(t->out, ",\"bytes\":%lld,\"link\":", json_num(json_find(e, "s"), 0));
            sb_json_str(t->out, link);
            sb_puts(t->out, "}");
            t->n++;
        }
    }
}

// The files of one torrent as a JSON array; NULL when there are none.
static char *flatten(const char *nodes) {
    tree *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    sbuf b;
    sb_init(&b);
    t->out = &b;
    sb_puts(&b, "[");
    add_files(nodes, 1, 0, t);
    sb_puts(&b, "]");
    char *json = t->n && b.data ? strdup(b.data) : NULL;
    sb_free(&b);
    free(t);
    return json;
}

// Asks what is in these torrents (AD_IDS at most) and keeps it, while gen is the account that counts. code gets the error of the
// last torrent that has one of its own. Returns what ad_call() does.
static int ask_files(const long long *ids, int n, int gen, char *code, size_t codelen, char *err, size_t errlen) {
    char form[AD_IDS * 32];
    size_t len = 0;
    for (int i = 0; i < n; i++) len += (size_t)snprintf(form + len, sizeof form - len, "%sid%%5B%%5D=%lld", i ? "&" : "", ids[i]);
    sbuf b;
    sb_init(&b);
    const int status = ad_call("POST", "/v4/magnet/files", form, 0, &b, code, codelen, err, errlen);
    if (status == 200) {
        pthread_mutex_lock(&g_lock);
        const int current = g_gen == gen;
        for (int i = 0; current && i < n; i++) keep_files_locked(ids[i], NULL); // asked; AllDebrid leaves out what it cannot give
        pthread_mutex_unlock(&g_lock);
        for (const char *m = json_array_first(json_find(ad_data(&b), "magnets")); current && m; m = json_array_next(m)) {
            const char *own = json_find(m, "error");
            if (own) field(own, "code", code, codelen);
            char *json = flatten(json_find(m, "files"));
            if (!json) continue;
            pthread_mutex_lock(&g_lock);
            if (g_gen == gen) keep_files_locked(json_num(json_find(m, "id"), 0), json);
            else free(json);
            pthread_mutex_unlock(&g_lock);
        }
    }
    sb_free(&b);
    return status;
}

// ---------- the lists ----------

static int newest_first(const void *a, const void *b) {
    const entry *x = a, *y = b;
    if (x->added != y->added) return x->added > y->added ? -1 : 1;
    return x->at - y->at;
}

static void entry_start(sbuf *out, const char *id, const char *name, long long bytes, long long added) {
    sb_puts(out, "{\"id\":");
    sb_json_str(out, id);
    sb_puts(out, ",\"filename\":");
    sb_json_str(out, name);
    sb_printf(out, ",\"bytes\":%lld,\"added\":%lld", bytes, added);
}

// A torrent, in Real-Debrid's words: "downloaded" (its files are there), "downloading" or "error". Returns 1 for the first of these.
static int magnet_entry(const char *m, entry *e, sbuf *out) {
    char id[32], name[1024];
    const long long size = json_num(json_find(m, "size"), 0), got = json_num(json_find(m, "downloaded"), 0);
    const long long code = json_num(json_find(m, "statusCode"), 0), done = json_num(json_find(m, "completionDate"), 0);
    e->id = json_num(json_find(m, "id"), 0);
    e->added = done > 0 ? done : json_num(json_find(m, "uploadDate"), 0);
    field(m, "filename", name, sizeof name);
    snprintf(id, sizeof id, "%lld", e->id);
    entry_start(out, id, name, size, e->added);
    int percent = size > 0 && got > 0 ? (int)((double)got * 100 / (double)size) : 0;
    if (code == 4) percent = 100;
    else if (percent > 99) percent = 99;
    sb_printf(out, ",\"status\":\"%s\",\"progress\":%d", code == 4 ? "downloaded" : code < 4 ? "downloading" : "error", percent);
    return code == 4;
}

// The last part of a link's address, for a saved link without a name.
static void name_of_link(const char *link, char *out, size_t len) {
    const char *p = strstr(link, "://");
    p = p ? p + 3 : link;
    size_t n = strcspn(p, "?#"), from = 0;
    while (n && p[n - 1] == '/') n--;
    for (size_t i = 0; i < n; i++)
        if (p[i] == '/') from = i + 1;
    size_t o = 0;
    for (size_t i = from; i < n && o + 4 < len; i++) { // url_decode() reads a "+" as a space, which it is not here
        if (p[i] == '+') memcpy(out + o, "%2B", 3), o += 3;
        else out[o++] = p[i];
    }
    out[o] = 0;
    url_decode(out);
}

static void link_entry(const char *l, entry *e, sbuf *out) {
    char link[2048], name[1024], host[128], id[20];
    field(l, "link", link, sizeof link);
    if (!field(l, "filename", name, sizeof name)) name_of_link(link, name, sizeof name);
    field(l, "host", host, sizeof host);
    uint64_t h = 14695981039346656037ull; // FNV-1a: the link has no id of its own
    for (const char *p = link; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ull;
    snprintf(id, sizeof id, "%016llx", (unsigned long long)h);
    e->added = json_num(json_find(l, "date"), 0);
    entry_start(out, id, name, json_num(json_find(l, "size"), 0), e->added);
    sb_puts(out, ",\"link\":");
    sb_json_str(out, link);
    sb_puts(out, ",\"host\":");
    sb_json_str(out, host);
}

// AllDebrid's answer as a list, newest first. ready (may be NULL) gets the ids of the torrents that have files, newest first.
static library *read_list(int which, const char *items, long long **ready, int *nready) {
    int n = 0;
    for (const char *i = json_array_first(items); i; i = json_array_next(i)) n++;
    library *l = calloc(1, sizeof *l);
    entry *all = calloc((size_t)n + 1, sizeof *all);
    char *is_ready = calloc((size_t)n + 1, 1);
    if (ready) *ready = calloc((size_t)n + 1, sizeof **ready), *nready = 0;
    if (!l || !all || !is_ready || (ready && !*ready)) {
        free(l), free(all), free(is_ready);
        return NULL;
    }
    l->e = all;
    for (const char *i = json_array_first(items); i; i = json_array_next(i)) {
        entry *e = &all[l->n];
        sbuf b;
        sb_init(&b);
        e->at = l->n;
        if (which == MAGNETS) is_ready[l->n] = (char)magnet_entry(i, e, &b);
        else link_entry(i, e, &b);
        if (!b.data) break; // out of memory: what is there so far
        e->json = b.data;
        l->n++;
    }
    qsort(all, (size_t)l->n, sizeof *all, newest_first);
    for (int i = 0; ready && i < l->n; i++)
        if (is_ready[all[i].at] && all[i].id > 0) (*ready)[(*nready)++] = all[i].id;
    free(is_ready);
    return l;
}

// Of the ready torrents, the newest AD_MAX_FILES have their files kept: those of any other torrent are dropped here. Returns how many
// of them AllDebrid was not asked about yet, with their ids moved to the front.
static int files_wanted(long long *ready, int nready, int gen) {
    int want = 0, kept = 0;
    if (nready > AD_MAX_FILES) nready = AD_MAX_FILES;
    pthread_mutex_lock(&g_lock);
    if (g_gen == gen) {
        for (int i = 0; i < g_nfiles; i++) {
            int there = 0;
            for (int k = 0; k < nready && !there; k++) there = ready[k] == g_files[i].id;
            if (there) g_files[kept++] = g_files[i];
            else free(g_files[i].json);
        }
        g_nfiles = kept;
        for (int i = 0; i < nready; i++)
            if (!files_locked(ready[i])) ready[want++] = ready[i];
    }
    pthread_mutex_unlock(&g_lock);
    return want;
}

// Reads the whole list from AllDebrid and keeps it. 200, or the HTTP status to answer with.
static int load_list(int which, char *err, size_t errlen) {
    const int gen = generation();
    char code[64];
    sbuf b;
    sb_init(&b);
    int status = which == MAGNETS ? ad_call("POST", "/v4.1/magnet/status", "", 0, &b, code, sizeof code, err, errlen)
                                  : ad_call("GET", "/v4/user/links", NULL, 0, &b, code, sizeof code, err, errlen);
    long long *ready = NULL;
    int nready = 0;
    library *l = NULL;
    if (status == 200) {
        l = read_list(which, json_find(ad_data(&b), which == MAGNETS ? "magnets" : "links"), which == MAGNETS ? &ready : NULL, &nready);
        if (!l) {
            snprintf(err, errlen, "out of memory");
            status = 500;
        }
    }
    sb_free(&b);
    if (l && ready) {
        const int64_t began = plat_now_ms();
        const int want = files_wanted(ready, nready, gen);
        for (int i = 0; i < want && status == 200; i += AD_IDS) {
            const int64_t took = plat_now_ms() - began;
            if (took < 0 || took > AD_FILES_BUDGET_MS) break;
            const int got = ask_files(ready + i, want - i < AD_IDS ? want - i : AD_IDS, gen, code, sizeof code, err, errlen);
            if (got == 401) status = 401; // the account, not these torrents
            else if (got != 200) { // the torrents are worth showing without: the next list asks again
                plat_log("AllDebrid gave no files for its torrents (%d %s)", got, code);
                break;
            }
        }
    }
    free(ready);
    if (status == 200) {
        pthread_mutex_lock(&g_lock);
        if (g_gen == gen) {
            library *old = g_list[which];
            g_list[which] = l;
            l = old;
        } else status = 401;
        pthread_mutex_unlock(&g_lock);
        if (status == 401) snprintf(err, errlen, NOT_LOGGED_IN); // signed out meanwhile
    }
    free_library(l);
    return status;
}

int ad_list(const char *what, int page, int limit, sbuf *out, char *err, size_t errlen) {
    const int which = !strcmp(what, "magnets") ? MAGNETS : !strcmp(what, "links") ? LINKS : LISTS;
    if (which == LISTS) {
        snprintf(err, errlen, "unknown list");
        return 404;
    }
    if (page < 1) page = 1;
    if (limit < 1) limit = 100;
    for (int load = page == 1;; load = 1) { // the first page is what AllDebrid has now, the others are of the same list
        const int status = load ? load_list(which, err, errlen) : 200;
        if (status != 200) return status;
        pthread_mutex_lock(&g_lock);
        const library *l = g_list[which];
        if (l) {
            sb_printf(out, "{\"ok\":true,\"page\":%d,\"total\":%d,\"data\":[", page, l->n);
            const long long from = (long long)(page - 1) * limit;
            for (long long i = from; i < l->n && i < from + limit; i++) {
                const contents *c = which == MAGNETS ? files_locked(l->e[i].id) : NULL;
                if (i > from) sb_puts(out, ",");
                sb_puts(out, l->e[i].json);
                if (c && c->json) sb_puts(out, ",\"files\":"), sb_puts(out, c->json);
                sb_puts(out, "}");
            }
            sb_puts(out, "]}");
        }
        pthread_mutex_unlock(&g_lock);
        if (l) return 200; // none: this service just started, or the account went meanwhile (then load_list() says so)
    }
}

int ad_files(const char *id, sbuf *out, char *err, size_t errlen) {
    const size_t digits = strspn(id, "0123456789");
    const long long n = digits && !id[digits] && digits <= 18 ? atoll(id) : 0;
    if (n <= 0) {
        snprintf(err, errlen, "bad torrent id");
        return 400;
    }
    const int gen = generation();
    char code[64] = "";
    for (int asked = 0;; asked = 1) {
        pthread_mutex_lock(&g_lock);
        const contents *c = files_locked(n);
        const int have = c && c->json, current = g_gen == gen;
        if (have && current) sb_printf(out, "{\"ok\":true,\"id\":\"%lld\",\"files\":", n), sb_puts(out, c->json), sb_puts(out, "}");
        pthread_mutex_unlock(&g_lock);
        if (!current) {
            snprintf(err, errlen, NOT_LOGGED_IN);
            return 401;
        }
        if (have) return 200;
        if (asked) {
            snprintf(err, errlen, "%s", code[0] && find_code(code) ? find_code(code)->text : "AllDebrid gives no files for this torrent right now: try again later");
            return 404;
        }
        const int status = ask_files(&n, 1, gen, code, sizeof code, err, errlen);
        if (status != 200) return status;
    }
}

// A newly uploaded magnet may be ready before it appears in the paged library. Query its
// exact ID without replacing the snapshot used by other pages. Only Ready has a file tree.
int ad_info(const char *id, sbuf *out, char *err, size_t errlen) {
    const size_t digits = strspn(id, "0123456789");
    if (!digits || digits > 18 || id[digits] || id[0] == '0') {
        snprintf(err, errlen, "bad torrent id");
        return 400;
    }
    const long long wanted = atoll(id);
    const int gen = generation();
    char form[32], code[64] = "";
    snprintf(form, sizeof form, "id=%lld", wanted);
    sbuf b;
    sb_init(&b);
    int status = ad_call("POST", "/v4.1/magnet/status", form, 0, &b, code, sizeof code, err, errlen);
    if (status == 200) {
        const char *rows = json_find(ad_data(&b), "magnets");
        const char *row = rows && *rows == '{' ? rows : json_array_first(rows);
        while (row && json_num(json_find(row, "id"), 0) != wanted)
            row = *rows == '[' ? json_array_next(row) : NULL;
        if (!row) {
            status = 404;
            snprintf(err, errlen, "AllDebrid has not listed this torrent yet.");
        } else {
            entry e = {0};
            int ready = magnet_entry(row, &e, out);
            if (ready) {
                sbuf files;
                sb_init(&files);
                status = ad_files(id, &files, err, errlen);
                if (status == 200) {
                    const char *list = json_find(files.data, "files");
                    const char *end = json_end(list);
                    if (list && end) {
                        sb_puts(out, ",\"files\":");
                        sb_add(out, list, (size_t)(end - list));
                    } else status = 502;
                }
                sb_free(&files);
            }
            sb_puts(out, "}");
        }
    }
    sb_free(&b);
    if (generation() != gen) {
        snprintf(err, errlen, NOT_LOGGED_IN);
        return 401;
    }
    return status;
}

// ---------- links ----------

static int delayed_ms(void) {
#ifndef __PROSPERO__
    const char *env = getenv("AD_DELAYED_POLL_MS"); // host tests
    if (env && atoi(env) > 0) return atoi(env);
#endif
    return AD_DELAYED_MS;
}

static int is_web(const char *url) { return !strncmp(url, "http://", 7) || !strncmp(url, "https://", 8); }

// Waits for a link that AllDebrid prepares under this id. 0 with the link in url, else -1.
static int wait_prepared(long long id, int64_t until, int (*keep_on)(void *), void *ud, char *url, size_t urllen, int *permanent, char *err,
                         size_t errlen) {
    const int every = delayed_ms();
    char form[40], code[64];
    snprintf(form, sizeof form, "id=%lld", id);
    for (;;) {
        const int in_time = plat_now_ms() + every < until;
        for (int waited = 0; waited < every; waited += 100) {
            if (keep_on ? !keep_on(ud) : httpd_stopped()) {
                err[0] = 0; // nobody waits for a reason
                return -1;
            }
            if (!in_time) break;
            plat_sleep_ms(every - waited < 100 ? every - waited : 100);
        }
        if (!in_time) { // the wait was the trying again
            snprintf(err, errlen, "AllDebrid is still preparing this file. Try again in a minute.");
            *permanent = 1;
            return -1;
        }
        sbuf b;
        sb_init(&b);
        const int status = ad_call("POST", "/v4/link/delayed", form, until, &b, code, sizeof code, err, errlen);
        const char *d = status == 200 ? ad_data(&b) : NULL;
        const long long state = json_num(json_find(d, "status"), 0);
        const int have = field(d, "link", url, urllen) && is_web(url);
        wipe(&b);
        if (have) return 0;
        url[0] = 0;
        const ad_code *known = find_code(code);
        if (status == 401 || (code[0] && !own_trouble(code))) {
            *permanent = status == 401 || (known && known->final);
            return -1;
        }
        if (d && state != 1) { // 2 is ready, and 3 that it did not work
            snprintf(err, errlen, "AllDebrid could not prepare this file: try again");
            return -1;
        } // no answer, or trouble of its own: the next question may get one
    }
}

int ad_unlock(const char *link, int wait_s, int (*keep_on)(void *), void *ud, char *url, size_t urllen, char *name, size_t namelen,
              long long *filesize, int *permanent, char *err, size_t errlen) {
    const int64_t until = plat_now_ms() + (int64_t)wait_s * 1000;
    *permanent = 0;
    url[0] = 0;
    const size_t n = strlen(link) * 3 + 16;
    char *form = malloc(n), code[64];
    if (!form) {
        snprintf(err, errlen, "out of memory");
        return -1;
    }
    memcpy(form, "link=", 5);
    url_encode(link, form + 5, n - 5);
    sbuf b;
    sb_init(&b);
    const int status = ad_call("POST", "/v4/link/unlock", form, until, &b, code, sizeof code, err, errlen);
    free(form);
    int rc = -1;
    if (status == 200) {
        const char *d = ad_data(&b);
        const long long prepared = json_num(json_find(d, "delayed"), 0);
        if (name) field(d, "filename", name, namelen);
        if (filesize) *filesize = json_num(json_find(d, "filesize"), -1);
        if (field(d, "link", url, urllen) && is_web(url)) rc = 0;
        else if (prepared > 0) rc = wait_prepared(prepared, until, keep_on, ud, url, urllen, permanent, err, errlen);
        else if (json_array_first(json_find(d, "streams"))) {
            snprintf(err, errlen, "AllDebrid offers this video in several qualities. Choose one on alldebrid.com.");
            *permanent = 1;
        } else snprintf(err, errlen, "AllDebrid gave no download link for this file");
    } else {
        const ad_code *known = find_code(code);
        *permanent = status == 401 || (known && known->final);
        if (!status && plat_now_ms() >= until - 1000) snprintf(err, errlen, "AllDebrid does not answer: try again in a minute");
    }
    if (rc) url[0] = 0;
    if (rc && err[0]) plat_log("AllDebrid gave no link (%d %s): %s", status, code, err);
    wipe(&b);
    return rc;
}

// ---------- search: adding a magnet ----------

// POST /v4/magnet/upload answers with a success even when it did not take the magnet: that is said in the magnet's own entry. The
// magnet and its name are never logged, and AllDebrid's own words neither: they may hold them.
int ad_search_add(const char *magnet, char *id, size_t idlen, char *err, size_t errlen) {
    const int64_t until = plat_now_ms() + AD_UPLOAD_S * 1000;
    static const char param[] = "magnets%5B%5D=";
    const size_t n = strlen(magnet) * 3 + sizeof param;
    char *form = malloc(n), code[64];
    id[0] = 0;
    if (!form) {
        snprintf(err, errlen, "out of memory");
        return 502;
    }
    memcpy(form, param, sizeof param);
    url_encode(magnet, form + sizeof param - 1, n - (sizeof param - 1));
    sbuf b;
    sb_init(&b);
    const int status = ad_call("POST", "/v4/magnet/upload", form, until, &b, code, sizeof code, err, errlen);
    free(form);
    int rc = status == 401 ? 401 : 502;
    if (status == 200) {
        const char *m = json_array_first(json_find(ad_data(&b), "magnets"));
        const long long got = json_num(json_find(m, "id"), 0);
        if (read_error(json_find(m, "error"), code, sizeof code, err, errlen)) rc = 502;
        else if (got > 0) snprintf(id, idlen, "%lld", got), rc = 0;
        else snprintf(err, errlen, "AllDebrid did not say whether it added this torrent: look at your torrents");
    } else if (!status && plat_now_ms() >= until - 1000) {
        snprintf(err, errlen, "AllDebrid did not answer in time: look at your torrents before you try again");
    }
    sb_free(&b);
    if (rc) plat_log("AllDebrid did not add a torrent (%d %s)", status, code);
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
    const int status = ask("GET", "/v4.1/pin/get", NULL, NULL, 0, &b, code, sizeof code, err, errlen);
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
    const int status = ask("POST", "/v4/pin/check", form, NULL, 0, &b, code, sizeof code, err, errlen);
    memset(form, 0, sizeof form); // it holds the secret
    const char *d = status == 200 ? ad_data(&b) : NULL;
    int r = POLL_ERROR; // err says why
    if (d && json_bool(json_find(d, "activated")) == 1) {
        if (field(d, "apikey", key, keylen)) r = POLL_OK;
        else snprintf(err, errlen, "AllDebrid approved the sign-in, but its answer holds no key");
    } else if (d) r = POLL_PENDING;
    else if (!strcmp(code, "PIN_EXPIRED") || !strcmp(code, "PIN_INVALID")) r = POLL_EXPIRED;
    else if (status == 429) r = POLL_SLOW_DOWN;
    else if (!status || status >= 500 || own_trouble(code)) r = POLL_NETWORK; // it may pass
    if (r != POLL_OK) memset(key, 0, keylen);
    wipe(&b);
    return r;
}
