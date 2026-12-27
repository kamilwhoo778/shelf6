// Installing finished downloads through ShadowMountPlus (SMP) or Kraken Mount.
// Both expose /api/v1 on loopback port 10101. Kraken also uses its native
// storage and library API on port 8097 (kraken.c).
//
// What this file does:
//   1 detects SMP (version and its capabilities, cached 30 s) and sends it requests: one function builds every
//     request, from a fixed table of the endpoints this service may use. Nothing that deletes or uninstalls is in it.
//   2 finds what can be installed in the files of finished downloads (a job's output, see dl_outputs): PKGs, game
//     folders and images, through SMP's `packages` listing; without SMP, .pkg files by their extension
//   3 installs them: a PKG through SMP's package queue, a game folder or image through `sources/install` into the
//     homebrew folder of the chosen drive, and, without SMP, a PKG through the console's own installer (instqueue.c)
//   4 refuses what is not safe (no room, already installed, a patch without its game, files still being written)
//   5 when the setting is on, installs finished PKGs by itself, and removes an installed item's downloaded files,
//     but only after it has confirmed the installation, and never on doubt
//   6 when the user asks on the Install or Downloads screen, deletes the downloaded files of one item or one finished
//     download, through the same remover and with the same guards; and never a game that ShadowMountPlus runs from them
// Everything that talks to SMP or the disk runs on one worker thread; the HTTP routes answer from what the worker
// keeps up to date. Locks: g_lock guards the tables here and is never held across an SMP request, a disk walk or a
// call into dl.c (which has a lock of its own).
#include "app.h"
#include "kraken.h"

#include <ctype.h>
#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define SMP_PORT 10101
#define SMP_BODY_MAX 4096 // the most a request body may hold (SMP's own limit)
#define SMP_JSON_CAP (4u << 20)
#define ICON_CAP (4u << 20)
#define ART_CAP (16u << 20)
#define CAPS_TTL_MS 30000 // how long what SMP can do is remembered
#define CAPS_RETRY_MS 5000 // ... when it did not answer
#define MAX_ITEMS 256
#define MAX_ROOTS 256
#define MAX_PER_ROOT 64
#define MAX_ACTIONS 64
#define MAX_DESTS 16
#define VERIFY_MS verify_ms() // how long to wait for SMP to show an installation (30 s)
#define GIB (1024ll * 1024 * 1024)
#define RESCAN_MIN_MS 2000       // the title asks for a new listing each time the Install screen is wanted: at most this often
#define ROOTS_REFRESH_MS 30000   // the roots are looked at again at least this often (kept files may have gone)
#define MAX_KNOWN 256
#define MAX_DISMISSED 256

// ---------- small helpers ----------

static int64_t verify_ms(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TEST_VERIFY_MS"); // host tests do not wait the 30 s
    if (e && atoi(e) > 0) return atoi(e);
#endif
    return 30000;
}

// How long what the console's records show must stay the same before it counts as finished (the installed package can
// appear before the installation ends).
static int64_t settle_ms(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TEST_SETTLE_MS"); // host tests do not wait the 15 s
    if (e && atoi(e) > 0) return atoi(e);
#endif
    return 15000;
}

static int64_t now_ms(void) { return plat_now_ms(); }

static int64_t dests_ttl_ms(void) { // how long the list of drives is trusted
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TEST_DESTS_TTL_MS");
    if (e && atoi(e) > 0) return atoi(e);
#endif
    return 10000;
}

static void size_text(long long b, char *out, size_t len) {
    if (b >= GIB) snprintf(out, len, "%.1f GB", (double)b / (double)GIB);
    else snprintf(out, len, "%.0f MB", (double)b / (1024.0 * 1024.0));
}

static int ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcasecmp(s + n - m, suffix);
}

static void jstr(const char *obj, const char *key, char *out, size_t len) {
    out[0] = 0;
    json_string(json_find(obj, key), out, len);
}
static long long jint(const char *obj, const char *key, long long def) { return json_int(json_find(obj, key), def); }
static int jbool(const char *obj, const char *key) { return json_bool(json_find(obj, key)) == 1; }

// Compares two versions such as "01.000.000" and "1.0": -1, 0, 1, or 2 when one of them is not made of numbers.
int ver_cmp(const char *a, const char *b) {
    if (!a || !b || !strpbrk(a, "0123456789") || !strpbrk(b, "0123456789")) return 2;
    for (;;) {
        while (*a && (*a < '0' || *a > '9')) a++;
        while (*b && (*b < '0' || *b > '9')) b++;
        if (!*a && !*b) return 0;
        long long x = 0, y = 0;
        if (*a) x = strtoll(a, (char **)&a, 10);
        if (*b) y = strtoll(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
    }
}

// Is p the same as root or below it (in whole path parts)?
static int inside(const char *root, const char *p) {
    size_t n = strlen(root);
    if (!n || strncmp(root, p, n)) return 0;
    return p[n] == 0 || p[n] == '/' || (n == 1 && root[0] == '/');
}

// Do a and b touch: are they the same, or is one inside the other?
static int overlaps(const char *a, const char *b) { return inside(a, b) || inside(b, a); }

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void dir_name(const char *path, char *out, size_t len) {
    snprintf(out, len, "%s", path);
    char *s = strrchr(out, '/');
    if (s && s != out) *s = 0;
    else if (s) s[1] = 0;
}

static void strip_slash(char *s) {
    for (size_t n = strlen(s); n > 1 && s[n - 1] == '/';) s[--n] = 0;
}

// ---------- the SMP client ----------

// The only endpoints this service may call. A path that is not here is a programming error: it is refused and logged.
// Only what is called is listed, and only read and install endpoints: nothing here deletes, uninstalls or ejects anything, and
// nothing may ever be added that does. `scan` asks it to look again (after a title update) and games/info, storage and
// files/mkdir are read or create-a-folder calls the install needs (drives and their space, the homebrew folder, the check
// that an install shows). games, images and manual/list only read: the games, images and manual sources it has registered,
// which are asked before downloaded files are deleted (they must not be a game it runs).
static const struct {
    const char *name;
    int get; // 1: GET with a query, 0: POST with a JSON body
} k_endpoints[] = {
    {"version", 0},           {"packages", 0},        {"packages/icon", 1},          {"packages/queue", 0},
    {"sources/install", 0},   {"games/storage/status", 0}, {"games/storage/cancel", 0}, {"scan", 0},
    {"storage", 0},           {"files/mkdir", 0},     {"games/info", 0},             {"games", 0},
    {"images", 0},            {"manual/list", 0},     {"manual/add", 0},
};

static int registration_path(const char *arg);

static int endpoint_allowed(const char *name, int get) {
    for (size_t i = 0; i < sizeof k_endpoints / sizeof *k_endpoints; i++)
        if (!strcmp(k_endpoints[i].name, name) && k_endpoints[i].get == get) return 1;
    return 0;
}

typedef struct {
    int http;     // 0 when SMP did not answer
    int ok;       // 2xx and no error status in the body
    char reason[40], error[240];
    sbuf body;
} smp_resp;

static void resp_free(smp_resp *r) { sb_free(&r->body); }

typedef struct {
    sbuf *out;
    size_t cap;
    int over;
} sink;

static size_t to_sink(char *p, size_t sz, size_t n, void *ud) {
    sink *s = ud;
    size_t len = sz * n;
    if (s->out->len + len > s->cap) {
        s->over = 1;
        return 0;
    }
    return sb_add(s->out, p, len) ? 0 : len;
}

int mount_http(const char *url, const char *arg, size_t cap, sbuf *out, int *over) {
    CURL *c = curl_easy_init();
    if (!c) return 0;
    sink s = {out, cap, 0};
    struct curl_slist *h = NULL;
    if (arg) h = curl_slist_append(h, "Content-Type: application/json");
    h = curl_slist_append(h, "Connection: close");
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sink);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    if (arg) {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, arg);
    }
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    if (over) *over = s.over;
    return rc == CURLE_OK ? (int)code : 0;
}

static int smp_port(void) {
    int port = SMP_PORT;
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_SMP_PORT"); // host tests run a stand-in
    if (e && atoi(e) > 0 && atoi(e) < 65536) port = atoi(e);
#endif
    return port;
}

// One request on its own connection: 1 s to connect, 10 s in all. get: GET endpoint?query, else POST endpoint json.
static void smp_call(const char *endpoint, int get, const char *arg, size_t cap, smp_resp *r) {
    memset(r, 0, sizeof *r);
    sb_init(&r->body);
    if (!endpoint_allowed(endpoint, get) || (!strcmp(endpoint, "manual/add") && !registration_path(arg))) {
        plat_log("smp: refused to call %s (not an endpoint this service may use)", endpoint);
        snprintf(r->error, sizeof r->error, "not allowed");
        return;
    }
    if (!get && arg && strlen(arg) > SMP_BODY_MAX) {
        plat_log("smp: refused a %zu byte request to %s (the limit is %d)", strlen(arg), endpoint, SMP_BODY_MAX);
        snprintf(r->error, sizeof r->error, "request too large");
        return;
    }
    char url[4400];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/api/v1/%s%s%s", smp_port(), endpoint, get ? "?" : "", get && arg ? arg : "");
    int over = 0;
    int code = mount_http(url, get ? NULL : arg ? arg : "{}", cap, &r->body, &over);
    if (!code) {
        snprintf(r->error, sizeof r->error, over ? "ShadowMountPlus sent too much" : "ShadowMountPlus did not answer");
        return;
    }
    r->http = code;
    r->ok = code >= 200 && code < 300;
    if (!get && r->body.data) { // a JSON answer says how it went too: status is zero, or an error number
        long long status = jint(r->body.data, "status", 0);
        if (status != 0) r->ok = 0;
        jstr(r->body.data, "error_reason", r->reason, sizeof r->reason);
        jstr(r->body.data, "error", r->error, sizeof r->error);
    }
}

static void smp_post(const char *endpoint, const char *json, smp_resp *r) { smp_call(endpoint, 0, json, SMP_JSON_CAP, r); }

// What SMP's refusal says, in plain words.
static void say_refusal(const smp_resp *r, char *out, size_t len) {
    const char *why = r->reason;
    if (!r->http) snprintf(out, len, "ShadowMountPlus did not answer.");
    else if (!strcmp(why, "pkg_already_installed")) snprintf(out, len, "This is already installed.");
    else if (!strcmp(why, "pkg_queued")) snprintf(out, len, "This is already in the install queue.");
    else if (!strcmp(why, "pkg_queue_full")) snprintf(out, len, "The install queue is full. Try again when some installs have finished.");
    else if (!strcmp(why, "pkg_base_missing")) snprintf(out, len, "The base game is not installed.");
    else if (!strcmp(why, "pkg_invalid")) snprintf(out, len, "ShadowMountPlus cannot read this package.");
    else if (!strcmp(why, "game_active") || !strcmp(why, "runtime_prepared") || !strcmp(why, "runtime_busy"))
        snprintf(out, len, "A game is running. Close it and try again.");
    else if (!strcmp(why, "rest_mode")) snprintf(out, len, "The console is in rest mode.");
    else if (r->http == 409 || !strcmp(why, "storage_busy") || !strcmp(why, "install_pending"))
        snprintf(out, len, "Another install or file job is running. Try again when it has finished.");
    else if (r->error[0]) snprintf(out, len, "ShadowMountPlus said: %s", r->error);
    else snprintf(out, len, "ShadowMountPlus refused it (HTTP %d).", r->http);
}


// ---------- tables ----------

enum { IS_READY, IS_STARTING, IS_QUEUED, IS_INSTALLING, IS_INSTALLED, IS_FAILED };
static const char *const state_names[] = {"ready", "starting", "queued", "installing", "installed", "failed"};
enum { CL_OFF, CL_PENDING, CL_DELETED, CL_KEPT }; // what happens to the downloaded files after the install
static const char *const cleanup_names[] = {"off", "pending", "deleted", "kept"};

typedef struct {
    char path[1024];           // the .pkg, game folder or image
    char root[1800], folder[1024]; // the job output it is in, and the download folder around that
    int job_id, root_is_file;
    int listed;                // the latest listing showed it
    char name[256], source_type[8]; // "pkg", "folder" or "image"
    char title_id[16], title_name[160], content_id[48], kind[8], version[24], icon_rev[64];
    long long size;            // what it takes to install: the package's size, or the measured size of a folder
    int installed, base_installed, base_queued, has_icon, replaceable;
    int kraken;                // folder or image sent to Kraken, independent of subsequent capability changes
    km_copy copy;
    int via_smp;               // classified through SMP (its title, kind and version are known)
    int rel;                   // 0 not installed, 1 the same version is installed, 2 a newer one is
    char installed_version[24];
    int state;
    char error[300], note[120];
    char dest[1024];           // a folder or image: the homebrew folder it goes to
    char token[33];            // installing through the console's own installer: its token in the install queue
    long long smp_job;         // the SMP storage job that does it
    int cancel_requested, auto_tried, q_completed_seen, queued_in_smp, ok_evidence;
    int was_head, q_ahead;     // seen as the entry the queue is working on; how many entries were ahead of it when last seen
    int64_t done, total;       // progress
    int cleanup, confirmed;
    char kept_reason[200];
    int64_t verify_deadline_ms, next_check_ms;
    int64_t settle_size, settle_since_ms; // a records-only answer seen with this size since then (verify_from_records)
    int verifying;
    int copy_runnable;         // a folder: the copy ShadowMountPlus made has been made runnable and read back
    int deleting;              // its downloaded files are being deleted at the user's request: nothing may start from them
    int partial;               // a deletion took only some of its files: it is not complete, so it is not installed from (deleting it again is fine)
} item;

typedef struct {
    char path[1800], folder[1024], busy[64];
    int root_is_file, ready, first_job, mode, dirty, seen;
    int remembered; // no job of the Downloads list is behind it: it is on the list of kept outputs (see "what stays")
} root_t; // mode: how it was classified (1 through SMP, 2 by extension), 0 not yet; dirty: a count of the requests to list it again

typedef struct {
    char path[1024], title_id[16], title_name[160], kind[8], version[24], icon_rev[64];
    long long size;
    int has_icon;
} qentry;

typedef struct {
    int valid;
    char state[16], operation[16], title_id[16], title_name[160], package_kind[12], source_type[12];
    char source[1024], destination[1024], error[240];
    long long job_id, total, processed, speed, elapsed_ms;
    double percent;
    int active, cancellable, result_status;
} curjob;

typedef struct {
    char path[1024], root[600], label[64];
    int exists, read_only, image_ready;
    long long free, total;
} dest_t;

enum { ACT_INSTALL, ACT_CANCEL, ACT_DESTS };
typedef struct {
    int type;
    char path[1024], dest[1024];
} action_t;

typedef struct {
    int64_t checked_ms;
    int ok, pkg_install, install_source, add_manual, kraken;
    int list_games, list_images, list_manual; // what it reports of the games it runs (listing them is read-only)
    char version[32], error[200];
} caps_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;      // wakes the worker
static pthread_cond_t g_fresh_cv = PTHREAD_COND_INITIALIZER; // the drives were listed
static item *g_items;
static int g_nitems;
static root_t g_roots[MAX_ROOTS];
static int g_nroots;
static caps_t g_caps;
static int g_seen_kraken; // keep protecting sources during an outage
static struct {
    int valid, running, completed, total, n;
    qentry e[32];
} g_queue;
static curjob g_cur;
static dest_t g_dests[MAX_DESTS];
static int g_ndests, g_dests_ok, g_dests_want;
static int64_t g_dests_ms;
static action_t g_actions[MAX_ACTIONS];
static int g_nactions;
static int64_t g_polled_ms, g_asked_ms;
static int g_started, g_fails; // the worker runs; consecutive polls SMP did not answer
static unsigned g_revision;
static unsigned g_roots_sig;    // dl_outputs_signature() when the roots were last made
static int g_roots_valid;
static int64_t g_roots_ms;      // when they were last made
static int64_t g_rescan_ms;     // when a rescan was last applied
static int g_rescan_pending;    // one came sooner than RESCAN_MIN_MS after that

// The deletions the user confirmed (see "deleting the downloaded files the user chose"): each runs on a thread of its own,
// one at a time, and its result stays here for a while so the title can read it from the list it polls anyway.
#define MAX_DELS 16
#define DEL_JOBS 256
#define DEL_KEEP_MS (10 * 60 * 1000)
enum { DS_QUEUED, DS_RUNNING, DS_DONE, DS_FAILED };
typedef struct {
    int id, state, kind, job_id, njobs, removed_jobs;
    int armed;                 // queued for good: the note is written and nothing else was found busy (until then no thread takes it)
    char name[256], key[1100], path[1800], real[1800], token[24], error[300], code[16];
    int jobs[DEL_JOBS];
    long long freed;
    int64_t done_ms;
} del_t;
static del_t g_dels[MAX_DELS];
static int g_ndels, g_del_seq, g_del_running;
static int g_del_epoch; // which run of the service the ids of its deletions belong to: they start at 1 with each (see start)

static int caps_usable(const caps_t *c) { return c->ok && c->pkg_install; }

static void caps_copy(caps_t *c) {
    pthread_mutex_lock(&g_lock);
    *c = g_caps;
    pthread_mutex_unlock(&g_lock);
}

// Deletion needs a fresh answer for its own decision. A transient failure there must not
// switch the install scanner to package-only mode and drop the images it is checking.
static caps_t read_caps(void) {
    smp_resp r;
    smp_post("version", "{}", &r);
    caps_t c;
    memset(&c, 0, sizeof c);
    c.checked_ms = now_ms();
    if (r.ok && r.body.data) {
        c.ok = 1;
        jstr(r.body.data, "shadowmount_version", c.version, sizeof c.version);
        if (!c.version[0]) {
            jstr(r.body.data, "kraken_mount_version", c.version, sizeof c.version);
            c.kraken = c.version[0] != 0;
        }
        for (const char *e = json_array_first(json_find(r.body.data, "capabilities")); e; e = json_array_next(e)) {
            char cap[48];
            if (json_string(e, cap, sizeof cap)) continue;
            if (!strcmp(cap, "pkg_install")) c.pkg_install = 1;
            else if (!strcmp(cap, "add_manual_source")) c.add_manual = 1;
            else if (!strcmp(cap, "install_game_source")) c.install_source = 1;
            else if (!strcmp(cap, "list_games")) c.list_games = 1;
            else if (!strcmp(cap, "list_images")) c.list_images = 1;
            else if (!strcmp(cap, "list_manual_sources")) c.list_manual = 1;
        }
        if (c.kraken) {
            c.pkg_install = 0; // keep PKGs on instqueue, never the SMP package queue
            c.install_source = c.add_manual = 1;
        }
    } else if (r.http) snprintf(c.error, sizeof c.error, "ShadowMountPlus answered, but not with its version");
    else snprintf(c.error, sizeof c.error, "ShadowMountPlus is not running");
    resp_free(&r);
    return c;
}

int km_active(void) {
    return read_caps().kraken;
}

static void caps_refresh(void) {
    pthread_mutex_lock(&g_lock);
    int64_t age = now_ms() - g_caps.checked_ms;
    int fresh = g_caps.checked_ms && age < (g_caps.ok ? CAPS_TTL_MS : CAPS_RETRY_MS);
    pthread_mutex_unlock(&g_lock);
    if (fresh) return;
    caps_t c = read_caps();
    pthread_mutex_lock(&g_lock);
    if (c.ok != g_caps.ok || c.pkg_install != g_caps.pkg_install || c.install_source != g_caps.install_source ||
        c.add_manual != g_caps.add_manual || c.kraken != g_caps.kraken || strcmp(c.version, g_caps.version)) g_revision++;
    if (c.kraken != g_caps.kraken) {
        g_dests_ok = g_ndests = 0;
        for (int i = 0; i < g_nroots; i++) g_roots[i].dirty++;
    }
    if (c.kraken) g_seen_kraken = 1;
    g_caps = c;
    pthread_mutex_unlock(&g_lock);
}

// Asks ShadowMountPlus to scan again and forget its failed attempts (the title update does this once the new title is in
// place): best effort, 1 when it answered.
int smp_scan(void) {
    smp_resp r;
    smp_post("scan", "{\"reset_attempts\":true}", &r);
    int ok = r.http >= 200 && r.http < 300;
    resp_free(&r);
    return ok;
}

// ---------- the drives ----------

#ifdef __PROSPERO__
#define DATA_ROOT "/data"
#define MNT_ROOT "/mnt"
#else
static const char *data_root(void) { return getenv("DEBRID_TEST_DATA") ? getenv("DEBRID_TEST_DATA") : "/data"; }
static const char *mnt_root(void) { return getenv("DEBRID_TEST_MNT") ? getenv("DEBRID_TEST_MNT") : "/mnt"; }
#define DATA_ROOT data_root()
#define MNT_ROOT mnt_root()
#endif

// Is mp the mount point of a drive a game can be installed to: the internal /data, /mnt/usb0..7, /mnt/ext0..1?
static int drive_mount(const char *mp) {
    if (!strcmp(mp, DATA_ROOT)) return 1;
    size_t n = strlen(MNT_ROOT);
    if (strncmp(mp, MNT_ROOT, n) || mp[n] != '/') return 0;
    const char *d = mp + n + 1;
    int max = !strncmp(d, "usb", 3) ? 7 : !strncmp(d, "ext", 3) ? 1 : -1;
    return max >= 0 && d[3] >= '0' && d[3] <= '0' + max && d[4] == 0;
}

int smp_image_name(const char *name) {
    return ends_with(name, ".ffpkg") || ends_with(name, ".exfat") ||
           ends_with(name, ".ffpfs") || ends_with(name, ".ffpfsc");
}

static void image_folder(const char *root, char *folder, size_t len) {
    snprintf(folder, len, "%s%s/debrid-manager/installations", root, !strcmp(root, DATA_ROOT) ? "" : "/data");
}

// Derive the only supported paths from the mounted drives. Do not let mkdir recreate an unplugged
// USB mount or follow a symlink out of the installation folder.
static int image_directory(const char *folder, int create) {
    if (!plat_path_allowed(folder)) return 0;
    char roots[66][300];
    int count = plat_roots(roots, 66);
    for (int i = 0; i < count; ++i) {
        const char *root = roots[i];
        if (!drive_mount(root)) continue;
        char path[1024];
        image_folder(root, path, sizeof path);
        if (strcmp(folder, path)) continue;
        struct stat st;
        if (stat(root, &st) || !S_ISDIR(st.st_mode)) return 0;
        dev_t device = st.st_dev;
        char *p = path + strlen(root) + 1;
        for (;;) {
            char *slash = strchr(p, '/');
            if (slash) *slash = 0;
            if (create && mkdir(path, 0777) && errno != EEXIST) return 0;
            if (lstat(path, &st) || !S_ISDIR(st.st_mode) || st.st_dev != device) return 0;
            if (!slash) return 1;
            *slash = '/';
            p = slash + 1;
        }
    }
    return 0;
}

int smp_image_directory(const char *folder) {
    return image_directory(folder, 0);
}

int smp_prepare_image(const char *folder, char *err, size_t errlen) {
    // The title asks for destinations before sending the job. Refuse an arbitrary folder even
    // if it happens to be writable, and re-check the mount before touching it.
    pthread_mutex_lock(&g_lock);
    int supported = g_caps.ok && g_caps.add_manual, offered = 0;
    for (int i = 0; g_dests_ok && i < g_ndests; ++i) {
        char expected[1024];
        image_folder(g_dests[i].root, expected, sizeof expected);
        if (g_dests[i].image_ready && !strcmp(folder, expected)) offered = 1;
    }
    pthread_mutex_unlock(&g_lock);
    if (!supported)
        snprintf(err, errlen, "Start ShadowMountPlus or Kraken Mount and try again.");
    else if (!offered || !image_directory(folder, 1))
        snprintf(err, errlen, "The installation drive is unavailable or its folder cannot be created.");
    else return 1;
    return 0;
}

// Even the generic SMP request helper may only register a finished image at a dedicated destination.
static int registration_path(const char *arg) {
    char path[1024], folder[1024];
    struct stat st;
    if (!arg || json_string(json_find(arg, "path"), path, sizeof path)) return 0;
    dir_name(path, folder, sizeof folder);
    return smp_image_name(base_name(path)) && image_directory(folder, 0) &&
           !lstat(path, &st) && S_ISREG(st.st_mode) && st.st_size > 0;
}

int smp_register_image(const char *path) {
    sbuf request;
    sb_init(&request);
    sb_puts(&request, "{\"path\":");
    sb_json_str(&request, path);
    sb_puts(&request, "}");
    smp_resp r;
    caps_t caps = read_caps();
    if (!caps.ok || !caps.add_manual) {
        sb_free(&request);
        return 0;
    }
    if (caps.kraken) {
        char folder[1024];
        dir_name(path, folder, sizeof folder);
        int ready = registration_path(request.data) && km_scan_images(folder);
        sb_free(&request);
        if (!ready) return 0;
        smp_scan();
        return 2; // accepted, not registered yet
    }
    smp_post("manual/add", request.data, &r);
    sb_free(&request);
    const int ok = r.ok && r.body.data && jint(r.body.data, "status", -1) == 0 &&
                   (jbool(r.body.data, "present") || jbool(r.body.data, "changed"));
    const int scan = ok && !jbool(r.body.data, "changed");
    resp_free(&r);
    if (scan) smp_scan();
    return ok;
}

static void drive_label(const char *root, char *out, size_t len) {
    if (!strcmp(root, DATA_ROOT)) snprintf(out, len, "Internal storage");
    else if (strstr(root, "/usb")) snprintf(out, len, "USB drive %d", atoi(strstr(root, "/usb") + 4) + 1);
    else if (strstr(root, "/ext0")) snprintf(out, len, "Extended storage");
    else if (strstr(root, "/ext1")) snprintf(out, len, "M.2 storage");
    else snprintf(out, len, "%s", root);
}

static int dest_cmp(const void *a, const void *b) { return strcmp(((const dest_t *)a)->root, ((const dest_t *)b)->root); }

// Lists the drives (worker): each drive's homebrew folder is where a game folder or image is installed to.
static void dests_refresh(void) {
    caps_t caps;
    caps_copy(&caps);
    smp_resp r = {0};
    if (caps.kraken) r.ok = km_state(&r.body);
    else smp_post("storage", "{}", &r);
    dest_t d[MAX_DESTS];
    int n = 0, ok = r.ok && r.body.data;
    if (ok) {
        const char *body = r.body.data;
        if (caps.kraken) {
            char roots[66][300];
            int count = plat_roots(roots, 66);
            for (const char *e = json_array_first(json_find(body, "drives")); e && n < MAX_DESTS; e = json_array_next(e)) {
                char root[600];
                jstr(e, "mount", root, sizeof root);
                if (!drive_mount(root) || jbool(e, "read_only")) continue;
                int local = 0;
                for (int i = 0; i < count; ++i) local |= !strcmp(root, roots[i]);
                struct stat st;
                if (!local || lstat(root, &st) || !S_ISDIR(st.st_mode) || access(root, W_OK)) continue;
                dest_t *dest = &d[n++];
                memset(dest, 0, sizeof *dest);
                snprintf(dest->root, sizeof dest->root, "%s", root);
                snprintf(dest->path, sizeof dest->path, "%s/homebrew", root);
                dest->exists = !lstat(dest->path, &st) && S_ISDIR(st.st_mode);
                dest->free = jint(e, "free", -1);
                dest->total = jint(e, "total", -1);
            }
        } else {
            for (const char *e = json_array_first(json_find(body, "destinations")); e && n < MAX_DESTS; e = json_array_next(e)) {
                char path[1024], root[600];
                jstr(e, "path", path, sizeof path);
                dir_name(path, root, sizeof root);
                if (strcmp(base_name(path), "homebrew") || !drive_mount(root) || jbool(e, "remote")) continue;
                memset(&d[n], 0, sizeof d[n]);
                snprintf(d[n].path, sizeof d[n].path, "%s", path);
                snprintf(d[n].root, sizeof d[n].root, "%s", root);
                d[n].exists = 1;
                d[n].free = jint(e, "available_bytes", jint(e, "free_bytes", -1));
                d[n].total = jint(e, "total_bytes", -1);
                d[n].read_only = jbool(e, "read_only");
                n++;
            }
            // A drive whose homebrew folder is not made yet is in the mounts: it gets the folder when something is installed.
            for (const char *e = json_array_first(json_find(body, "mounts")); e && n < MAX_DESTS; e = json_array_next(e)) {
                char mp[600];
                jstr(e, "mount_point", mp, sizeof mp);
                if (!drive_mount(mp) || jbool(e, "read_only")) continue;
                int have = 0;
                for (int i = 0; i < n; i++) have |= !strcmp(d[i].root, mp);
                if (have) continue;
                memset(&d[n], 0, sizeof d[n]);
                snprintf(d[n].root, sizeof d[n].root, "%s", mp);
                snprintf(d[n].path, sizeof d[n].path, "%s/homebrew", mp);
                d[n].free = jint(e, "available_bytes", jint(e, "free_bytes", -1));
                d[n].total = jint(e, "total_bytes", -1);
                n++;
            }
            int internal = 0;
            for (int i = 0; i < n; i++) internal |= !strcmp(d[i].root, DATA_ROOT);
            if (!internal && n < MAX_DESTS) { // the internal storage is always there, with or without its folder
                memset(&d[n], 0, sizeof d[n]);
                snprintf(d[n].root, sizeof d[n].root, "%s", DATA_ROOT);
                snprintf(d[n].path, sizeof d[n].path, "%s/homebrew", DATA_ROOT);
                d[n].free = d[n].total = -1;
                n++;
            }
        }
        qsort(d, (size_t)n, sizeof d[0], dest_cmp);
        // The homebrew destination list can include empty mount points. For direct installs,
        // intersect it with the console's current local mounts before offering any path.
        char roots[66][300];
        int mounted = plat_roots(roots, 66);
        for (int i = 0; i < n; i++) {
            drive_label(d[i].root, d[i].label, sizeof d[i].label);
            for (int m = 0; m < mounted && !d[i].read_only; ++m) {
                if (strcmp(d[i].root, roots[m])) continue;
                struct stat st;
                if (stat(roots[m], &st) || !S_ISDIR(st.st_mode) || access(roots[m], W_OK)) continue;
                d[i].image_ready = 1;
                if (d[i].free < 0) d[i].free = plat_free_space(roots[m]);
                break;
            }
        }
    }
    resp_free(&r);
    pthread_mutex_lock(&g_lock);
    g_dests_ok = ok;
    g_dests_ms = now_ms();
    g_dests_want = 0;
    if (ok) {
        memcpy(g_dests, d, sizeof d[0] * (size_t)n);
        g_ndests = n;
    } else g_ndests = 0;
    g_revision++;
    pthread_cond_broadcast(&g_fresh_cv);
    pthread_mutex_unlock(&g_lock);
}

// ---------- finding what can be installed ----------

typedef struct {
    char path[1024], source_type[8], name[256], title_id[16], title_name[160], content_id[48], kind[8], version[24],
        icon_rev[64];
    long long size;
    int installed, base_installed, base_queued, has_icon, replaceable;
} found_t;

// Adds up the files below path (links are not followed): the size a game folder takes. -1 when it is too big to walk.
static long long tree_size(const char *path, int depth, long *budget) {
    struct stat st;
    if (lstat(path, &st)) return 0;
    if (S_ISREG(st.st_mode)) return st.st_size;
    if (!S_ISDIR(st.st_mode) || depth > 40) return 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    long long total = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (--*budget < 0) {
            closedir(d);
            return -1;
        }
        char child[2100];
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        long long n = tree_size(child, depth + 1, budget);
        if (n < 0) {
            closedir(d);
            return -1;
        }
        total += n;
    }
    closedir(d);
    return total;
}

static long long measure(const char *path) {
    long budget = 2000000;
    return tree_size(path, 0, &budget);
}

// One folder through SMP's `packages` listing, all its pages. want: only the entry with exactly this path. Folders
// that are not games go to dirs (to be looked into). 0 when listed, -1 when SMP could not (its refusal is in r).
static int smp_list(const char *dir, const char *want, found_t *f, int *nf, int max, char (*dirs)[1024], int *nd,
                    int maxd, smp_resp *last) {
    long offset = 0;
    for (int page = 0; page < 60; page++) {
        sbuf req;
        sb_init(&req);
        sb_puts(&req, "{\"path\":");
        sb_json_str(&req, dir);
        sb_printf(&req, ",\"offset\":%ld}", offset);
        smp_resp r;
        smp_post("packages", req.data, &r);
        sb_free(&req);
        if (!r.ok || !r.body.data) {
            *last = r;
            return -1;
        }
        const char *body = r.body.data;
        for (const char *e = json_array_first(json_find(body, "entries")); e; e = json_array_next(e)) {
            char path[1100];
            jstr(e, "path", path, sizeof path);
            if (!path[0] || strlen(path) >= 1024 || (want && strcmp(path, want))) continue;
            int is_dir = jbool(e, "directory");
            if (jbool(e, "installable")) {
                if (*nf >= max) continue;
                found_t *x = &f[(*nf)++];
                memset(x, 0, sizeof *x);
                snprintf(x->path, sizeof x->path, "%s", path);
                jstr(e, "source_type", x->source_type, sizeof x->source_type);
                if (strcmp(x->source_type, "folder") && strcmp(x->source_type, "image"))
                    snprintf(x->source_type, sizeof x->source_type, "pkg");
                jstr(e, "name", x->name, sizeof x->name);
                if (!x->name[0]) snprintf(x->name, sizeof x->name, "%s", base_name(path));
                jstr(e, "title_id", x->title_id, sizeof x->title_id);
                jstr(e, "title_name", x->title_name, sizeof x->title_name);
                jstr(e, "content_id", x->content_id, sizeof x->content_id);
                jstr(e, "kind", x->kind, sizeof x->kind);
                if (strcmp(x->kind, "base") && strcmp(x->kind, "patch") && strcmp(x->kind, "dlc"))
                    snprintf(x->kind, sizeof x->kind, "unknown");
                jstr(e, "version", x->version, sizeof x->version);
                jstr(e, "icon_revision", x->icon_rev, sizeof x->icon_rev);
                x->size = jint(e, "size_bytes", 0);
                x->installed = jbool(e, "installed");
                x->base_installed = jbool(e, "base_installed");
                x->base_queued = jbool(e, "base_queued");
                x->has_icon = jbool(e, "has_icon");
                x->replaceable = jbool(e, "replaceable");
            } else if (is_dir && dirs && *nd < maxd && !jbool(e, "backport")) {
                snprintf(dirs[(*nd)++], 1024, "%s", path);
            }
        }
        int more = jbool(body, "truncated");
        long limit = (long)jint(body, "limit", 256);
        resp_free(&r);
        if (!more) return 0;
        offset += limit > 0 ? limit : 256;
    }
    return 0;
}

// Through SMP: the root itself if it is a package, game folder or image (it is in the listing of its parent), else
// what is below it. Returns the count, or -1 when SMP could not list it.
static int classify_smp(const root_t *rt, found_t *f, int max, smp_resp *last) {
    int nf = 0, nd = 0;
    char parent[1800];
    dir_name(rt->path, parent, sizeof parent);
    if (smp_list(parent, rt->path, f, &nf, max, NULL, &nd, 0, last)) return -1;
    if (nf || rt->root_is_file) return nf;
    char (*dirs)[1024] = malloc(128 * 1024);
    int *depth = calloc(128, sizeof *depth);
    int rc = 0;
    if (dirs && depth) {
        snprintf(dirs[0], 1024, "%s", rt->path);
        nd = 1;
        for (int i = 0; i < nd && i < 120 && !rc; i++) {
            int before = nd;
            rc = smp_list(dirs[i], NULL, f, &nf, max, dirs, &nd, 120, last);
            for (int k = before; k < nd; k++) depth[k] = depth[i] + 1;
            while (nd > before && depth[nd - 1] > 5) nd--; // not deeper than five folders
        }
    } else rc = -1;
    free(dirs);
    free(depth);
    return rc ? -1 : nf;
}

// Local classification for Kraken and the console installer. A game folder
// is a single source, even if it contains other packages.
static int has_game_param(const char *dir);

static void local_source(found_t *x, const char *path, const char *type, long long size) {
    memset(x, 0, sizeof *x);
    snprintf(x->path, sizeof x->path, "%s", path);
    snprintf(x->source_type, sizeof x->source_type, "%s", type);
    snprintf(x->name, sizeof x->name, "%s", base_name(path));
    snprintf(x->title_name, sizeof x->title_name, "%s", x->name);
    snprintf(x->kind, sizeof x->kind, "game");
    x->size = size;
    if (strcmp(type, "folder")) return;
    char param[1100];
    snprintf(param, sizeof param, "%s/sce_sys/param.json", path);
    int fd = open(param, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return; // a PS4 folder may only have param.sfo
    char *buf = malloc(65537);
    ssize_t n = buf ? read(fd, buf, 65536) : -1;
    close(fd);
    if (n > 0) {
        buf[n] = 0;
        jstr(buf, "titleId", x->title_id, sizeof x->title_id);
        jstr(buf, "contentVersion", x->version, sizeof x->version);
        const char *lp = json_find(buf, "localizedParameters");
        char title[160];
        jstr(json_find(lp, "en-US"), "titleName", title, sizeof title);
        if (title[0]) snprintf(x->title_name, sizeof x->title_name, "%s", title);
    }
    free(buf);
}

static void scan_fs(const char *path, int depth, found_t *f, int *nf, int max, int kraken) {
    struct stat st;
    if (lstat(path, &st) || depth > 5 || *nf >= max) return;
    if (kraken && strlen(path) < 1024 && base_name(path)[0] != '.') {
        if (S_ISREG(st.st_mode) && smp_image_name(path) && st.st_size > 0) {
            local_source(&f[(*nf)++], path, "image", st.st_size);
            return;
        }
        if (S_ISDIR(st.st_mode)) {
            char eboot[1100];
            snprintf(eboot, sizeof eboot, "%s/eboot.bin", path);
            struct stat bin;
            if (!lstat(eboot, &bin) && S_ISREG(bin.st_mode) && has_game_param(path)) {
                local_source(&f[(*nf)++], path, "folder", 0);
                return;
            }
        }
    }
    if (S_ISREG(st.st_mode)) {
        if (!ends_with(path, ".pkg") || st.st_size <= 0) return;
        found_t *x = &f[(*nf)++];
        memset(x, 0, sizeof *x);
        snprintf(x->path, sizeof x->path, "%s", path);
        snprintf(x->source_type, sizeof x->source_type, "pkg");
        snprintf(x->name, sizeof x->name, "%s", base_name(path));
        snprintf(x->title_name, sizeof x->title_name, "%.*s", (int)(strlen(x->name) - 4), x->name);
        snprintf(x->kind, sizeof x->kind, "unknown");
        x->size = st.st_size;
        pkg_meta m; // the package's own header says what it is
        if (!pkg_read_meta(path, &m)) {
            snprintf(x->title_id, sizeof x->title_id, "%s", m.title_id);
            if (m.title_name[0]) snprintf(x->title_name, sizeof x->title_name, "%s", m.title_name);
            snprintf(x->content_id, sizeof x->content_id, "%s", m.content_id);
            snprintf(x->version, sizeof x->version, "%s", m.app_ver);
            snprintf(x->kind, sizeof x->kind, "%s", m.kind == PKG_BASE ? "base" : m.kind == PKG_PATCH ? "patch" : m.kind == PKG_DLC ? "dlc" : "unknown");
        }
        return;
    }
    if (!S_ISDIR(st.st_mode)) return;
    DIR *d = opendir(path);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && *nf < max) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[2100];
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        if (strlen(child) < 1024) scan_fs(child, depth + 1, f, nf, max, kraken);
    }
    closedir(d);
}

// games/info for a title: 1 when SMP answered (body in r), 0 when not.
static int game_info(const char *title_id, smp_resp *r) {
    sbuf req;
    sb_init(&req);
    sb_puts(&req, "{\"title_id\":");
    sb_json_str(&req, title_id);
    sb_puts(&req, "}");
    smp_post("games/info", req.data, r);
    sb_free(&req);
    return r->ok && r->body.data;
}

// The folder ShadowMountPlus lists a title from. 1 when it answered (path is "" when it does not list the title), 0 when
// it did not answer.
int smp_game_path(const char *title_id, char *path, size_t len) {
    path[0] = 0;
    smp_resp r;
    int ok = game_info(title_id, &r);
    if (ok) {
        jstr(r.body.data, "path", path, len);
        strip_slash(path);
    }
    resp_free(&r);
    return ok;
}

// What an item's own installation looks like in a games/info answer: 0 not installed, 1 the same version is
// installed (or one whose version cannot be told), 2 a newer one is. ver gets the installed version.
static int relation(const item *it, const char *info, char *ver, size_t vlen) {
    ver[0] = 0;
    if (!strcmp(it->kind, "patch")) {
        const char *patch = json_find(info, "patch");
        if (!patch || !jbool(patch, "installed")) return 0;
        jstr(patch, "version", ver, vlen);
    } else if (!strcmp(it->kind, "dlc")) {
        int found = 0;
        for (const char *e = json_array_first(json_find(info, "dlc")); e && it->content_id[0]; e = json_array_next(e)) {
            char cid[64];
            jstr(e, "content_id", cid, sizeof cid);
            if (!strcmp(cid, it->content_id)) {
                found = 1;
                jstr(e, "version", ver, vlen);
            }
        }
        if (!found) return 0;
    } else {
        if (!(jbool(info, "installed") || jbool(info, "installed_pkg"))) return 0;
        jstr(info, "base_version", ver, vlen);
        if (!ver[0]) jstr(info, "version", ver, vlen);
    }
    int c = ver_cmp(it->version, ver);
    return c == 2 || c == 0 ? 1 : c < 0 ? 2 : 0;
}

// The same as relation(), from the console's own records (installed.c) instead of SMP's answer. ver gets the version.
static int rel_from_records(const item *it, char *ver, size_t vlen) {
    char src[120];
    ver[0] = 0;
    if (installed_state(it->title_id, it->kind, it->content_id, ver, vlen, src, sizeof src) != INST_YES) {
        ver[0] = 0;
        return 0;
    }
    int c = ver_cmp(it->version, ver);
    return c == 2 || c == 0 ? 1 : c < 0 ? 2 : 0;
}

static item *find_item_locked(const char *path) {
    for (int i = 0; i < g_nitems; i++)
        if (!strcmp(g_items[i].path, path)) return &g_items[i];
    return NULL;
}

static int item_busy(const item *it) {
    return it->state == IS_STARTING || it->state == IS_QUEUED || it->state == IS_INSTALLING;
}

static void drop_item_locked(int i) {
    memmove(&g_items[i], &g_items[i + 1], (size_t)(g_nitems - i - 1) * sizeof g_items[0]);
    g_nitems--;
}

// ---------- what stays on the Install screen ----------

// A finished download's output that holds something installable is remembered here, in a small file of the service's own
// data folder, so the Install screen does not depend on the Downloads list: "Automatically remove completed entries",
// "Clear finished" and a restart of the service (a title update brings one) leave it as it is. An output leaves the list
// when its files are gone, when nothing installable is left in it (all of it was installed and cleaned up, or dismissed),
// and an item the user dismissed is remembered as dismissed (its files are never touched) until its file is gone.
// The file is written whole to a temporary name and renamed over the old one. Lines, tab separated:
//   R <1 when the output is a file> <download folder> <output>
//   D <path of a dismissed item>
typedef struct {
    char root[1800], folder[1024];
    int root_is_file;
} known_t;

static known_t g_known[MAX_KNOWN];
static int g_nknown;
static char g_dismissed[MAX_DISMISSED][1024];
static int g_ndismissed;
// The deletions that were asked for and did not end cleanly: the paths whose files may be only partly there (see "deleting the
// downloaded files the user chose"). Written to installs.txt before anything is removed and cleared when it is all gone, so a
// restart in the middle of one is still known afterwards.
#define MAX_PEND 32
typedef struct {
    char path[1800];
    int ended;        // 1: it ended with some files left (P in the file); 0: it may not have ended (X)
    int live;         // 1: this run's own deletion of it is queued or running: its files are not marked as partly deleted for that
    int was_partial;  // 1: it was a note of files only partly there before that deletion started (it stays so while it runs)
    int ended_before; // what ended was then, for putting it back when that deletion takes nothing
} pend_t;
static pend_t g_pend[MAX_PEND];
static int g_npend;
static int g_known_dirty;
static pthread_mutex_t g_known_file_lock = PTHREAD_MUTEX_INITIALIZER; // taken before g_lock, never inside it

static int plain_path(const char *p) { return p[0] == '/' && !strpbrk(p, "\t\r\n"); }

static const char *known_file(void) {
    static char path[700];
    snprintf(path, sizeof path, "%s/installs.txt", plat_app_dir());
    return path;
}

static int known_find_locked(const char *root) {
    for (int i = 0; i < g_nknown; i++)
        if (!strcmp(g_known[i].root, root)) return i;
    return -1;
}

static void known_add_locked(const char *root, const char *folder, int root_is_file) {
    if (known_find_locked(root) >= 0 || g_nknown >= MAX_KNOWN || !plain_path(root) || !plain_path(folder)) return;
    known_t *k = &g_known[g_nknown++];
    snprintf(k->root, sizeof k->root, "%s", root);
    snprintf(k->folder, sizeof k->folder, "%s", folder);
    k->root_is_file = root_is_file;
    g_known_dirty = 1;
}

static void known_remove_locked(const char *root) {
    int i = known_find_locked(root);
    if (i < 0) return;
    memmove(&g_known[i], &g_known[i + 1], (size_t)(g_nknown - i - 1) * sizeof g_known[0]);
    g_nknown--;
    g_known_dirty = 1;
}

// Are the files at or around path only partly there, as far as the notes say? A note whose deletion is queued or running now does
// not say so (its files are whole until it removes them, and it says how it ended); one from before this start (the service
// stopped in the middle of it), or from a deletion that ended with files left, does, and so does a note of that kind that a new
// deletion is going over again.
static int pend_partial_locked(const char *path) {
    for (int i = 0; i < g_npend; i++)
        if ((!g_pend[i].live || g_pend[i].was_partial) && overlaps(path, g_pend[i].path)) return 1;
    return 0;
}

static int pend_find_locked(const char *path) {
    for (int i = 0; i < g_npend; i++)
        if (!strcmp(g_pend[i].path, path)) return i;
    return -1;
}

// The deletion of path is queued: its note is written (live). 1 when the note is new, 0 when there was one (it ended with files left,
// or the service stopped in it: the files stay marked as partly there, and a P becomes an X in the file), -1 when it could not be kept.
static int pend_add_locked(const char *path) {
    int i = pend_find_locked(path);
    if (i >= 0) {
        pend_t *n = &g_pend[i];
        n->was_partial = !n->live;
        n->ended_before = n->ended;
        n->live = 1;
        if (n->ended) g_known_dirty = 1;
        n->ended = 0;
        return 0;
    }
    if (g_npend >= MAX_PEND || !plain_path(path) || strlen(path) >= sizeof g_pend[0].path) return -1;
    pend_t *n = &g_pend[g_npend++];
    memset(n, 0, sizeof *n);
    snprintf(n->path, sizeof n->path, "%s", path);
    n->live = 1;
    g_known_dirty = 1;
    return 1;
}

static void pend_drop_locked(int i) {
    memmove(&g_pend[i], &g_pend[i + 1], (size_t)(g_npend - i - 1) * sizeof g_pend[0]);
    g_npend--;
    g_known_dirty = 1;
}

// The deletion that wrote the note of exactly this path did not take anything: a note it made goes, and one that was there goes back
// to what it was.
static void pend_undo_locked(const char *path) {
    int i = pend_find_locked(path);
    if (i < 0) return;
    pend_t *n = &g_pend[i];
    if (!n->was_partial) {
        pend_drop_locked(i);
        return;
    }
    n->live = 0;
    if (n->ended != n->ended_before) g_known_dirty = 1;
    n->ended = n->ended_before;
}

// path is gone for good: it and every note inside it are no longer in doubt.
static void pend_remove_locked(const char *path) {
    for (int i = g_npend - 1; i >= 0; i--)
        if (inside(path, g_pend[i].path)) pend_drop_locked(i);
}

// The deletion of path ended with some of its files left: it is not what it was, and a restart does not make it so again.
static void pend_ended_locked(const char *path) {
    int i = pend_find_locked(path);
    if (i < 0) return;
    g_pend[i].live = 0;
    g_pend[i].was_partial = 0;
    if (!g_pend[i].ended) g_known_dirty = 1;
    g_pend[i].ended = 1;
}

static int dismissed_find_locked(const char *path) {
    for (int i = 0; i < g_ndismissed; i++)
        if (!strcmp(g_dismissed[i], path)) return i;
    return -1;
}

static void dismissed_add_locked(const char *path) {
    if (dismissed_find_locked(path) >= 0 || !plain_path(path) || strlen(path) >= sizeof g_dismissed[0]) return;
    if (g_ndismissed == MAX_DISMISSED) { // the oldest goes
        memmove(g_dismissed[0], g_dismissed[1], (size_t)(MAX_DISMISSED - 1) * sizeof g_dismissed[0]);
        g_ndismissed--;
    }
    snprintf(g_dismissed[g_ndismissed++], sizeof g_dismissed[0], "%s", path);
    g_known_dirty = 1;
}

// Writes the list if it changed. Called without g_lock. 0 when what is in the file is what is in memory, -1 when it could not be
// written (it is tried again with the next change).
static int known_flush(void) {
    pthread_mutex_lock(&g_known_file_lock);
    sbuf b;
    sb_init(&b);
    int saved = 0;
    pthread_mutex_lock(&g_lock);
    int dirty = g_known_dirty;
    g_known_dirty = 0;
    if (dirty) {
        for (int i = 0; i < g_nknown; i++) sb_printf(&b, "R\t%d\t%s\t%s\n", g_known[i].root_is_file, g_known[i].folder, g_known[i].root);
        for (int i = 0; i < g_ndismissed; i++) sb_printf(&b, "D\t%s\n", g_dismissed[i]);
        for (int i = 0; i < g_npend; i++) sb_printf(&b, "%c\t%s\n", g_pend[i].ended ? 'P' : 'X', g_pend[i].path);
    }
    pthread_mutex_unlock(&g_lock);
    if (dirty) {
        char tmp[720];
        snprintf(tmp, sizeof tmp, "%s.tmp", known_file());
        int ok = 0;
        int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd >= 0) {
            size_t at = 0;
            while (at < b.len) {
                ssize_t n = write(fd, b.data + at, b.len - at);
                if (n <= 0) break;
                at += (size_t)n;
            }
            ok = at == b.len && fsync(fd) == 0;
            close(fd);
        }
        if (!ok || rename(tmp, known_file())) {
            plat_log("installs: could not save the list of kept downloads (%s)", strerror(errno));
            unlink(tmp);
            pthread_mutex_lock(&g_lock);
            g_known_dirty = 1; // tried again with the next change
            pthread_mutex_unlock(&g_lock);
            saved = -1;
        }
    }
    sb_free(&b);
    pthread_mutex_unlock(&g_known_file_lock);
    return saved;
}

// At start: what was kept. Each line is checked; one that is not what it should be is ignored.
static void known_load(void) {
    FILE *f = fopen(known_file(), "rb");
    if (!f) return;
    char line[4000];
    int stale = 0; // a note of a deletion that had ended: the file is written again without it
    pthread_mutex_lock(&g_lock);
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        if (line[0] == 'R' && line[1] == '\t') {
            char *file = line + 2, *folder = strchr(file, '\t');
            if (!folder) continue;
            *folder++ = 0;
            char *root = strchr(folder, '\t');
            if (!root) continue;
            *root++ = 0;
            if (plain_path(folder) && plain_path(root) && strcmp(folder, root) && inside(folder, root) && plat_path_allowed(folder))
                known_add_locked(root, folder, file[0] == '1');
        } else if (line[0] == 'D' && line[1] == '\t' && plain_path(line + 2)) dismissed_add_locked(line + 2);
        else if ((line[0] == 'X' || line[0] == 'P') && line[1] == '\t' && plain_path(line + 2) && plat_path_allowed(line + 2)) {
            // A deletion that had not ended when it stopped (X), or one that ended with files left (P). What is left of it is not
            // what it was: it is marked as partly deleted when it is listed, and for X the title is told. When nothing is left the
            // deletion had ended and only its note stayed.
            struct stat st;
            if (lstat(line + 2, &st)) {
                stale = 1;
                continue;
            }
            if (pend_add_locked(line + 2) < 0) continue;
            pend_t *note = &g_pend[pend_find_locked(line + 2)];
            note->live = 0; // a note from before this start: no deletion of this run is behind it
            note->was_partial = 0;
            note->ended = line[0] == 'P';
            if (line[0] == 'P') continue;
            if (g_ndels >= MAX_DELS) continue;
            del_t *d = &g_dels[g_ndels++];
            memset(d, 0, sizeof *d);
            d->id = ++g_del_seq;
            d->armed = 1;
            d->state = DS_FAILED;
            d->done_ms = now_ms();
            snprintf(d->name, sizeof d->name, "%s", base_name(line + 2));
            snprintf(d->key, sizeof d->key, "%.*s", (int)sizeof d->key - 1, line + 2);
            snprintf(d->path, sizeof d->path, "%s", line + 2);
            snprintf(d->error, sizeof d->error, "The deletion of %s did not finish, so part of its files may be left. Delete the downloaded files again to remove the rest.", d->name);
            snprintf(d->code, sizeof d->code, "interrupted");
            plat_log("installs: a deletion of %s did not finish before the service stopped", line + 2);
        }
    }
    g_known_dirty = stale;
    pthread_mutex_unlock(&g_lock);
    fclose(f);
}

#define PARTIAL_TEXT "Some of its files could not be deleted, so it is not complete any more. Delete the downloaded files again to remove the rest."

// What was only partly deleted is not what it was: it must not be installed from, so it fails with the reason (deleting it again is
// still possible).
static void item_partial_locked(item *it) {
    if (item_busy(it)) return;
    it->state = IS_FAILED;
    it->partial = 1;
    it->queued_in_smp = 0;
    snprintf(it->error, sizeof it->error, "%s", PARTIAL_TEXT);
}

// The note that these files were only partly there is gone (they were downloaded again): they are what they were.
static void item_whole_locked(item *it) {
    it->partial = 0;
    if (it->state == IS_FAILED && !strcmp(it->error, PARTIAL_TEXT)) {
        it->state = IS_READY;
        it->error[0] = 0;
    }
}

// Is a deletion the user asked for (queued or running) going to take files at or around path? Called with g_lock held.
static int del_overlaps_locked(const char *path) {
    for (int i = 0; i < g_ndels; i++)
        if ((g_dels[i].state == DS_QUEUED || g_dels[i].state == DS_RUNNING) && (overlaps(path, g_dels[i].path) || overlaps(path, g_dels[i].real)))
            return 1;
    return 0;
}

// Is something being deleted at the user's request at, below or around this item (its mark may lag a moment behind)?
static int item_deleting_locked(const item *it) { return it->deleting || del_overlaps_locked(it->path); }

// Lists a root again and brings the table up to date; what an install has recorded about an item is kept.
static void classify_root(int ri) {
    root_t rt;
    pthread_mutex_lock(&g_lock);
    rt = g_roots[ri];
    pthread_mutex_unlock(&g_lock);
    caps_t caps;
    caps_copy(&caps);
    found_t *f = calloc(MAX_PER_ROOT, sizeof *f);
    if (!f) return;
    int auto_on = 0;
    dl_install_settings_get(&auto_on, NULL, NULL, 0);
    int nf = 0, mode = 2;
    if (caps_usable(&caps)) {
        smp_resp last;
        memset(&last, 0, sizeof last);
        sb_init(&last.body);
        nf = classify_smp(&rt, f, MAX_PER_ROOT, &last);
        if (nf >= 0) mode = 1;
        else {
            plat_log("installs: SMP could not list %s (%s): going by file names", rt.path, last.error[0] ? last.error : "no reason");
            nf = 0;
            if (!last.http) { // it did not answer: look again soon
                pthread_mutex_lock(&g_lock);
                g_caps.checked_ms = 0;
                pthread_mutex_unlock(&g_lock);
            }
        }
        resp_free(&last);
    }
    if (mode == 2) scan_fs(rt.path, 0, f, &nf, MAX_PER_ROOT, caps.kraken);
    for (int i = 0; i < nf; i++) // a game folder lists no size: it is measured
        if (!strcmp(f[i].source_type, "folder") && f[i].size <= 0) {
            long long n = measure(f[i].path);
            f[i].size = n > 0 ? n : 0;
        }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nitems; i++)
        if (!strcmp(g_items[i].root, rt.path)) g_items[i].listed = 0;
    for (int i = 0; i < nf; i++) {
        if (dismissed_find_locked(f[i].path) >= 0) continue; // the user took it off the list; its files are as they were
        item *it = find_item_locked(f[i].path);
        if (!it) {
            if (g_nitems >= MAX_ITEMS) continue;
            it = &g_items[g_nitems++];
            memset(it, 0, sizeof *it);
            snprintf(it->path, sizeof it->path, "%s", f[i].path);
            // Only what turns up while the setting is on is installed by itself: not what was downloaded before a restart.
            it->auto_tried = !auto_on || rt.remembered;
        }
        snprintf(it->root, sizeof it->root, "%s", rt.path);
        snprintf(it->folder, sizeof it->folder, "%s", rt.folder);
        it->job_id = rt.first_job;
        it->root_is_file = rt.root_is_file;
        it->listed = 1;
        it->via_smp = mode == 1;
        snprintf(it->name, sizeof it->name, "%s", f[i].name);
        snprintf(it->source_type, sizeof it->source_type, "%s", f[i].source_type);
        snprintf(it->title_id, sizeof it->title_id, "%s", f[i].title_id);
        snprintf(it->title_name, sizeof it->title_name, "%s", f[i].title_name);
        snprintf(it->content_id, sizeof it->content_id, "%s", f[i].content_id);
        snprintf(it->kind, sizeof it->kind, "%s", f[i].kind);
        snprintf(it->version, sizeof it->version, "%s", f[i].version);
        snprintf(it->icon_rev, sizeof it->icon_rev, "%s", f[i].icon_rev);
        it->size = f[i].size;
        it->installed = f[i].installed;
        it->base_installed = f[i].base_installed;
        it->base_queued = f[i].base_queued;
        it->has_icon = f[i].has_icon;
        it->replaceable = f[i].replaceable;
        // Files that are being deleted, now, are not to be installed from, whether they are inside the deletion or around it, and a
        // deletion that has ended clears that. Files that an earlier deletion only partly took (or that the service stopped in the
        // middle of) are not complete; a deletion that is running does not make them so.
        it->deleting = del_overlaps_locked(it->path);
        if (pend_partial_locked(it->path)) item_partial_locked(it);
        else if (it->partial) item_whole_locked(it);
    }
    // What is no longer there goes, unless an install is using it or it records a clean-up that removed it.
    for (int i = g_nitems - 1; i >= 0; i--) {
        item *it = &g_items[i];
        if (strcmp(it->root, rt.path) || it->listed || item_busy(it) || it->cleanup == CL_DELETED) continue;
        drop_item_locked(i);
    }
    g_roots[ri].mode = mode;
    // A request to list it again that came while this ran stays (the count is not the one this started from).
    if (g_roots[ri].dirty == rt.dirty) g_roots[ri].dirty = 0;
    // The output is kept for the Install screen while something installable is in it, and forgotten when nothing is.
    int live = 0;
    for (int i = 0; i < g_nitems; i++) {
        const item *it = &g_items[i];
        if (!strcmp(it->root, rt.path) && it->cleanup != CL_DELETED && (it->listed || item_busy(it) || it->verifying)) live++;
    }
    if (live) known_add_locked(rt.path, rt.folder, rt.root_is_file);
    else known_remove_locked(rt.path);
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    free(f);
    known_flush();
    if (mode != 1) { // without SMP: what is installed, from the console's own records
        pthread_mutex_lock(&g_lock);
        int cnt = g_nitems;
        item *copy = malloc((size_t)(cnt ? cnt : 1) * sizeof *copy);
        if (copy) memcpy(copy, g_items, (size_t)cnt * sizeof *copy);
        pthread_mutex_unlock(&g_lock);
        for (int i = 0; copy && i < cnt; i++) {
            item *it = &copy[i];
            if (strcmp(it->root, rt.path) || !it->title_id[0] || strcmp(it->source_type, "pkg")) continue;
            char ver[24], src[120], bver[8];
            int rel = rel_from_records(it, ver, sizeof ver);
            int base = !strcmp(it->kind, "patch") || !strcmp(it->kind, "dlc")
                           ? installed_state(it->title_id, "base", NULL, bver, sizeof bver, src, sizeof src) != INST_NO
                           : rel != 0;
            pthread_mutex_lock(&g_lock);
            item *live = find_item_locked(it->path);
            if (live) {
                live->rel = rel;
                live->installed = !strcmp(live->kind, "patch") || !strcmp(live->kind, "dlc") ? live->installed : rel != 0;
                live->base_installed = base;
                snprintf(live->installed_version, sizeof live->installed_version, "%s", ver);
                g_revision++;
            }
            pthread_mutex_unlock(&g_lock);
        }
        free(copy);
        return;
    }
    // Which of them are installed already, and at what version: one games/info for each title.
    struct {
        char id[16];
        smp_resp r;
        int ok;
    } gi[24];
    int ngi = 0;
    pthread_mutex_lock(&g_lock);
    int n = g_nitems;
    item *snap = malloc((size_t)(n ? n : 1) * sizeof *snap);
    if (snap) memcpy(snap, g_items, (size_t)n * sizeof *snap);
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; snap && i < n; i++) {
        item *it = &snap[i];
        if (strcmp(it->root, rt.path) || !it->title_id[0]) continue;
        if (!(it->installed || it->base_installed || strcmp(it->kind, "base"))) { // SMP lists it as not installed (any more)
            pthread_mutex_lock(&g_lock);
            item *gone = find_item_locked(it->path);
            if (gone) {
                gone->rel = 0;
                gone->installed_version[0] = 0;
            }
            pthread_mutex_unlock(&g_lock);
            continue;
        }
        int k;
        for (k = 0; k < ngi && strcmp(gi[k].id, it->title_id); k++) {}
        if (k == ngi) {
            if (ngi == 24) continue;
            snprintf(gi[k].id, sizeof gi[k].id, "%s", it->title_id);
            gi[k].ok = game_info(it->title_id, &gi[k].r);
            ngi++;
        }
        char ver[24] = "";
        int rel;
        if (gi[k].ok) rel = relation(it, gi[k].r.body.data, ver, sizeof ver);
        else { // SMP did not answer: the console's own records say
            rel = rel_from_records(it, ver, sizeof ver);
            if (!rel && (it->installed || it->base_installed)) rel = 1;
        }
        pthread_mutex_lock(&g_lock);
        item *live = find_item_locked(it->path);
        if (live) {
            live->rel = rel;
            snprintf(live->installed_version, sizeof live->installed_version, "%s", ver);
        }
        pthread_mutex_unlock(&g_lock);
    }
    for (int k = 0; k < ngi; k++) resp_free(&gi[k].r);
    free(snap);
}

// ---------- removing downloaded files ----------

// Removes what is below path: links are removed, never followed, and nothing on another device is entered.
static void rm_inner(const char *path, dev_t dev, int depth) {
    struct stat st;
    if (lstat(path, &st)) return;
    if (!S_ISDIR(st.st_mode) || depth > 60) {
        unlink(path);
        return;
    }
    if (st.st_dev != dev) return;
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[2100];
            snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            rm_inner(child, dev, depth + 1);
        }
        closedir(d);
    }
    rmdir(path);
}

// The one place that deletes downloaded files. path (a file, or a folder with everything in it) must be inside root,
// the output of a finished job, and root must be inside folder, the download folder: all by their real paths, so a
// link or a ".." cannot lead out. The download folder itself, a link, and anything that is not there are refused.
// 0 when it is gone; otherwise why not (in plain words).
static int remove_download(const char *folder, const char *root, const char *path, char *why, size_t wlen) {
    char rf[PATH_MAX], rr[PATH_MAX], rp[PATH_MAX];
    struct stat st;
    if (!folder[0] || !root[0] || !path[0] || !realpath(folder, rf) || !realpath(root, rr)) {
        snprintf(why, wlen, "The download folder could not be checked.");
        return -1;
    }
    if (lstat(path, &st)) {
        snprintf(why, wlen, "The files are no longer there.");
        return -1;
    }
    if (S_ISLNK(st.st_mode) || !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) || !realpath(path, rp)) {
        snprintf(why, wlen, "The files are a link, not the files themselves.");
        return -1;
    }
    if (!strcmp(rf, "/") || !strcmp(rr, rf) || !inside(rf, rr)) {
        snprintf(why, wlen, "The files are not inside the download folder.");
        return -1;
    }
    if (!inside(rr, rp)) {
        snprintf(why, wlen, "The files are not inside this download.");
        return -1;
    }
    plat_log("installs: removing %s (download %s)", rp, rr);
    rm_inner(rp, st.st_dev, 0);
    if (!lstat(rp, &st)) {
        snprintf(why, wlen, "The files could not be removed.");
        return -1;
    }
    return 0;
}

// ---------- making a game folder runnable ----------

// ShadowMountPlus copies each file of a game folder with the file's own mode, but extraction leaves files at 0644 (or
// whatever the archive and the umask allow), and a FreeBSD exec refuses a regular file without an execute bit even for
// root: eboot.bin and the modules would reach the drive unable to start, or a module that is not 0755 is refused by
// the loader. The console scene's convention, which ShadowMountPlus itself follows for the files it makes, is 0777 for
// every file and folder of a game: no module type can be missed and nothing loses a write bit the game needs. It is
// done twice: on the downloaded folder before ShadowMountPlus copies it, and on the copy afterwards, which is then read
// back (a drive may keep modes of its own). Only the copy decides: a USB drive in exFAT refuses chmod on the downloaded
// folder, which is normal, so there a failure is logged once and the install goes on.
#define RUNNABLE_MODE 0777
#define RUNNABLE_DEPTH 40 // levels below the game folder that are looked at (the entries in it are level 1); deeper is not a game

typedef struct {
    dev_t dev;            // the game folder's own device: nothing of another one is touched
    int copy;             // which of the two it is (a host test can make the modes of one of them fail)
    int changed;          // how many entries had their mode set
    int failed;           // how many could not be set (the walk goes on: the copy's read-back decides)
    char first_path[1200]; // the first of them
    int first_errno;
    char bad_path[1200];  // the entry that stopped the walk or failed the read-back
    int bad_errno;        // why, or 0 for a read-back that found a mode without the execute bits
    mode_t bad_mode;
} runnable_ctx;

typedef int (*runnable_fn)(const char *path, const struct stat *st, int depth, runnable_ctx *c);

static int runnable_bad(runnable_ctx *c, const char *path, int err) {
    if (!c->bad_path[0]) snprintf(c->bad_path, sizeof c->bad_path, "%s", path);
    c->bad_errno = err;
    return -1;
}

// Sets the mode of the file or folder at path, which lstat described as st (so a link that took its place since is not
// followed). Never relies on the umask. 0 when it is set; otherwise -1 with errno.
static int set_runnable_mode(const char *path, const struct stat *st, int copy) {
#ifndef __PROSPERO__
    const char *hook = getenv("DEBRID_TEST_CHMOD_FAIL_FILE"); // host tests: "source NAME" or "copy NAME" cannot be changed
    if (hook && *hook) {
        char line[300] = "";
        FILE *f = fopen(hook, "r");
        if (f) {
            if (fgets(line, sizeof line, f)) line[strcspn(line, "\r\n")] = 0;
            fclose(f);
            const char *name = strchr(line, ' ');
            const char *stage = copy ? "copy" : "source";
            if (name && (size_t)(name - line) == strlen(stage) && !strncmp(line, stage, strlen(stage)) && !strcmp(name + 1, base_name(path))) {
                errno = EPERM;
                return -1;
            }
        }
    }
#else
    (void)copy;
#endif
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd >= 0) {
        struct stat now;
        int rc = -1;
        if (fstat(fd, &now) || now.st_dev != st->st_dev || now.st_ino != st->st_ino) errno = ENOENT; // not the one that was looked at
        else rc = fchmod(fd, RUNNABLE_MODE);
        int e = errno;
        close(fd);
        errno = e;
        return rc;
    }
    if (errno != EACCES) return -1;
    // No right to read it (a mode 0 file of ours still can be changed): the same file again, then by name
    struct stat now;
    if (lstat(path, &now) || now.st_dev != st->st_dev || now.st_ino != st->st_ino) {
        errno = ENOENT;
        return -1;
    }
    return chmod(path, RUNNABLE_MODE);
}

// Calls fn for each entry of the folder at path (level depth), which is a plain folder on the walk's device. Links are
// never followed: fn sees them as links, and a file or folder below the depth limit stops the walk.
static int runnable_each(const char *path, int depth, runnable_ctx *c, runnable_fn fn) {
    DIR *d = opendir(path);
    if (!d) return runnable_bad(c, path, errno);
    int rc = 0;
    struct dirent *e;
    while (!rc && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[2100];
        struct stat cs;
        if (snprintf(child, sizeof child, "%s/%s", path, e->d_name) >= (int)sizeof child) rc = runnable_bad(c, path, ENAMETOOLONG);
        else if (lstat(child, &cs)) rc = runnable_bad(c, child, errno);
        else if ((S_ISDIR(cs.st_mode) || S_ISREG(cs.st_mode)) && depth >= RUNNABLE_DEPTH)
            rc = runnable_bad(c, child, ENAMETOOLONG); // an entry below the limit: too deep to be a game
        else rc = fn(child, &cs, depth + 1, c);
    }
    closedir(d);
    return rc;
}

// Sets the mode of every file and folder at and below path (already looked at as st) that is not 0777 yet. Links are
// never followed and never changed, nothing that is not a plain file or folder is touched, and nothing on another device
// is entered. A mode that cannot be set is counted, not an error. 0, or -1 with bad_path and bad_errno when the walk
// could not go on (a folder it could not look into, or one too deep).
static int runnable_walk(const char *path, const struct stat *st, int depth, runnable_ctx *c) {
    if (S_ISLNK(st->st_mode) || !(S_ISREG(st->st_mode) || S_ISDIR(st->st_mode)) || st->st_dev != c->dev) return 0;
    if ((st->st_mode & 07777) != RUNNABLE_MODE) {
        if (!set_runnable_mode(path, st, c->copy)) c->changed++;
        else if (!c->failed++) {
            snprintf(c->first_path, sizeof c->first_path, "%s", path);
            c->first_errno = errno;
        }
    }
    return S_ISDIR(st->st_mode) ? runnable_each(path, depth, c, runnable_walk) : 0;
}

// Reads the modes back: every folder, eboot.bin at the game folder's top and every .prx and .sprx at any depth (the
// whole name ends so: "x.prx.esbak" is an ordinary file) must have all their execute bits. A folder that is a mount point
// of another device cannot be checked (nor was it walked), so it fails too. 0, or -1 with bad_path (and
// bad_mode when that is the entry's mode, or bad_errno when it could not be looked at).
static int runnable_check(const char *path, const struct stat *st, int depth, runnable_ctx *c) {
    if (S_ISDIR(st->st_mode) && st->st_dev != c->dev) return runnable_bad(c, path, EXDEV); // a mount point: it cannot be checked
    if (S_ISLNK(st->st_mode) || !(S_ISREG(st->st_mode) || S_ISDIR(st->st_mode)) || st->st_dev != c->dev) return 0;
    const char *name = base_name(path);
    int needs = S_ISDIR(st->st_mode) || ends_with(name, ".prx") || ends_with(name, ".sprx") || (depth == 1 && !strcasecmp(name, "eboot.bin"));
    if (needs && (st->st_mode & 0111) != 0111) {
        c->bad_mode = st->st_mode & 07777;
        return runnable_bad(c, path, 0);
    }
    return S_ISDIR(st->st_mode) ? runnable_each(path, depth, c, runnable_check) : 0;
}

// One log line for a walk: what it set, what it could not set (the first of them) and where it had to stop. On the
// downloaded files, when something was left undone, it says that the install goes on and the copy is checked after it.
static void runnable_report(const char *what, const char *root, const runnable_ctx *c, int stopped, int going_on) {
    char note[1800] = "";
    if (c->failed) snprintf(note, sizeof note, "; %d could not be set (the first, %s: %s)", c->failed, c->first_path, strerror(c->first_errno));
    if (stopped) {
        size_t n = strlen(note);
        snprintf(note + n, sizeof note - n, "; it stopped at %s: %s", c->bad_path, strerror(c->bad_errno));
    }
    if (going_on && note[0]) {
        size_t n = strlen(note);
        snprintf(note + n, sizeof note - n, "; going on, the copy is checked after the install");
    }
    if (c->changed || note[0]) plat_log("installs: %s %s: %d set to %04o%s", what, root, c->changed, RUNNABLE_MODE, note);
}

// Makes the game folder at path (the output of a finished job, root, inside the download folder: the checks of
// remove_download, by real paths) runnable before ShadowMountPlus copies it, as far as the drive allows. -1 when a guard
// refuses the folder (it is gone, a link, or not inside the download), with the reason in plain words: the install must
// not start. Anything else is logged and is 0: what the drive will not take is decided on the copy.
static int make_runnable(const char *folder, const char *root, const char *path, char *why, size_t wlen) {
    char rf[PATH_MAX], rr[PATH_MAX], rp[PATH_MAX];
    struct stat st;
    if (!folder[0] || !root[0] || !path[0] || !realpath(folder, rf) || !realpath(root, rr)) {
        snprintf(why, wlen, "The download folder could not be checked.");
        return -1;
    }
    if (lstat(path, &st)) {
        snprintf(why, wlen, "The files are no longer there.");
        return -1;
    }
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode) || !realpath(path, rp)) {
        snprintf(why, wlen, "The files are a link, not the files themselves.");
        return -1;
    }
    if (!strcmp(rf, "/") || !strcmp(rr, rf) || !inside(rf, rr)) {
        snprintf(why, wlen, "The files are not inside the download folder.");
        return -1;
    }
    if (!inside(rr, rp)) {
        snprintf(why, wlen, "The files are not inside this download.");
        return -1;
    }
    runnable_ctx c;
    memset(&c, 0, sizeof c);
    c.dev = st.st_dev;
    int stopped = runnable_walk(rp, &st, 0, &c) != 0;
    runnable_report("downloaded files", rp, &c, stopped, 1);
    return 0;
}

// The same for the copy ShadowMountPlus made (name, inside home, the drive's homebrew folder), and then the read-back.
// 1 when there is no copy to look at (ShadowMountPlus runs the game from its source: nothing to do here); 0 when the copy
// is runnable; -1 when not, with the path of what is not (relative to the homebrew folder) and why, in plain words. This is
// the gate: only the folders, eboot.bin and the modules can fail it, another file that keeps its mode does not matter.
static int copy_runnable(const char *home, const char *name, char *why, size_t wlen) {
    char target[1200], rh[PATH_MAX], rt[PATH_MAX];
    struct stat st;
    if (!home[0] || !name[0] || snprintf(target, sizeof target, "%s/%s", home, name) >= (int)sizeof target || lstat(target, &st)) return 1;
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode) || !realpath(home, rh) || !realpath(target, rt) || !strcmp(rh, "/") ||
        !strcmp(rh, rt) || !inside(rh, rt)) {
        snprintf(why, wlen, "%s could not be made runnable: it is not a folder inside the homebrew folder.", name);
        return -1;
    }
    runnable_ctx c;
    memset(&c, 0, sizeof c);
    c.dev = st.st_dev;
    c.copy = 1;
    int stopped = runnable_walk(rt, &st, 0, &c) != 0;
    runnable_report("the copy", rt, &c, stopped, 0);
    c.bad_path[0] = 0; // what the walk could not do is for the read-back to find again
    c.bad_errno = 0;
    int bad = lstat(rt, &st) ? runnable_bad(&c, rt, errno) : runnable_check(rt, &st, 0, &c); // the folder's own mode, as it is now
    if (bad) {
        const char *rel = !strncmp(c.bad_path, rh, strlen(rh)) && c.bad_path[strlen(rh)] == '/' ? c.bad_path + strlen(rh) + 1 : c.bad_path;
        if (c.bad_errno) snprintf(why, wlen, "%s could not be made runnable: %s.", rel, strerror(c.bad_errno));
        else snprintf(why, wlen, "%s could not be made runnable: its mode is %04o.", rel, (unsigned)c.bad_mode);
        return -1;
    }
    return 0;
}

// ---------- checking an installation ----------

// V_SETTLING: the records show it installed as it should be (or nearly); only a repeated answer makes it V_STRICT.
enum { V_NOT_YET, V_UNKNOWN, V_INSTALLED, V_STRICT, V_SETTLING };

static int read_param(const char *dir, char *id, size_t idlen, char *ver, size_t verlen) {
    char path[1200];
    snprintf(path, sizeof path, "%s/sce_sys/param.json", dir);
    struct stat st;
    if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 64 * 1024) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char *text = calloc(1, (size_t)st.st_size + 1);
    size_t n = text ? fread(text, 1, (size_t)st.st_size, f) : 0;
    fclose(f);
    if (!text || n != (size_t)st.st_size) {
        free(text);
        return -1;
    }
    id[0] = ver[0] = 0;
    json_string(json_find(text, "titleId"), id, idlen);
    json_string(json_find(text, "contentVersion"), ver, verlen);
    free(text);
    return id[0] ? 0 : -1;
}

static int is_file(const char *path, long long *size) {
    struct stat st;
    if (lstat(path, &st) || !S_ISREG(st.st_mode)) return 0;
    if (size) *size = st.st_size;
    return 1;
}

// Is this item installed, as SMP and the disk show it now? why gets the reason when it is installed but not
// confirmed enough to delete its files, or when it cannot be told.
// A package, from the console's own records (installed.c), which is all there is without ShadowMountPlus. The package can
// show up before the installation ends, so these records alone never make a delete: a strict answer needs
//   (a) the installed package (a base's app.pkg, a patch's patch.pkg, the .pkg in a DLC's folder) to be the same size as the
//       downloaded one, with the title's version (a DLC: exactly its content id) in its header,
//   (b) for a base, app.db (when it can be read) to have a row for the title, and
//   (c) the same answer, with the same size, on two looks that are settle_ms() apart (the caller keeps the time).
// This gives V_SETTLING with *seen set to that size when (a) and (b) hold now; with *seen 0 and why set when something is
// still missing (kept with that reason at the deadline); V_INSTALLED for another version; V_NOT_YET when not installed.
static int verify_from_records(const item *it, char *why, size_t wlen, long long *seen) {
    installed_info d;
    int st = installed_detail(it->title_id, it->kind, it->content_id, &d);
    if (st != INST_YES) {
        snprintf(why, wlen, "The installation could not be confirmed.");
        return V_NOT_YET;
    }
    long long want = 0;
    int dlc = !strcmp(it->kind, "dlc");
    if (!dlc) {
        int c = ver_cmp(it->version, d.version);
        if (c != 0) {
            snprintf(why, wlen, c == 2 ? "The installed version could not be read." : "A different version is installed.");
            return V_INSTALLED;
        }
    }
    if (dlc && !d.pkg_ok) snprintf(why, wlen, "No installed package with this content id was found.");
    else if (!is_file(it->path, &want) || want <= 0 || d.size != want)
        snprintf(why, wlen, "The installed package is not the same size as the download.");
    else if (!dlc && !strcmp(it->kind, "base") && d.appdb == 0) snprintf(why, wlen, "The system's app list has no entry for this game.");
    else {
        *seen = d.size;
        snprintf(why, wlen, "The installation was not finished long enough to be sure.");
        return V_SETTLING;
    }
    return V_SETTLING; // with *seen 0
}

static int verify_item(const item *it, char *why, size_t wlen, long long *seen) {
    why[0] = 0;
    *seen = 0;
    if (!it->title_id[0]) {
        snprintf(why, wlen, "The installation could not be confirmed.");
        return V_UNKNOWN;
    }
    if (it->token[0]) return verify_from_records(it, why, wlen, seen); // installed by the console itself: only the records can say
    smp_resp r;
    int ok = game_info(it->title_id, &r);
    if (!ok) { // SMP gave no answer: the console's records are the cross-check
        resp_free(&r);
        if (!strcmp(it->source_type, "pkg")) return verify_from_records(it, why, wlen, seen);
        return V_NOT_YET;
    }
    const char *info = r.body.data;
    char ipath[1100];
    jstr(info, "path", ipath, sizeof ipath);
    strip_slash(ipath);
    int rc = V_NOT_YET;
    if (ipath[0] && inside(it->path, ipath)) { // SMP runs the game from the downloaded files: they are in use
        snprintf(why, wlen, "ShadowMountPlus uses these files as the game's source.");
        rc = V_INSTALLED;
    } else if (!strcmp(it->source_type, "pkg")) {
        char ver[24] = "";
        if (!strcmp(it->kind, "patch")) {
            const char *patch = json_find(info, "patch");
            if (patch && jbool(patch, "installed")) {
                jstr(patch, "version", ver, sizeof ver);
                if (ver[0] && ver_cmp(ver, it->version) == 0) rc = V_STRICT;
                else if (ver[0]) {
                    snprintf(why, wlen, "A different patch version is installed.");
                    rc = V_INSTALLED;
                } else { // installed, but ShadowMountPlus gives no version: the console's records may say
                    char rwhy[300] = "";
                    long long rseen = 0;
                    int rv = verify_from_records(it, rwhy, sizeof rwhy, &rseen);
                    if (rv == V_SETTLING) {
                        rc = rv;
                        *seen = rseen;
                        snprintf(why, wlen, "%s", rwhy);
                    } else {
                        snprintf(why, wlen, "The installed patch version could not be read.");
                        rc = V_INSTALLED;
                    }
                }
            }
        } else if (!strcmp(it->kind, "dlc")) {
            for (const char *e = json_array_first(json_find(info, "dlc")); e && it->content_id[0]; e = json_array_next(e)) {
                char cid[64];
                jstr(e, "content_id", cid, sizeof cid);
                if (!strcmp(cid, it->content_id)) rc = V_STRICT;
            }
        } else if (jbool(info, "installed") || jbool(info, "installed_pkg")) {
            jstr(info, "base_version", ver, sizeof ver);
            if (ver[0] && it->version[0] && ver_cmp(ver, it->version) != 0) {
                snprintf(why, wlen, "A different version of the game is installed.");
                rc = V_INSTALLED;
            } else if (!ver[0]) { // installed, but ShadowMountPlus gives no version: the console's records may say
                char rwhy[300] = "";
                long long rseen = 0;
                if (verify_from_records(it, rwhy, sizeof rwhy, &rseen) == V_SETTLING) {
                    rc = V_SETTLING;
                    *seen = rseen;
                    snprintf(why, wlen, "%s", rwhy);
                } else {
                    snprintf(why, wlen, "The installed version of the game could not be read.");
                    rc = V_INSTALLED;
                }
            } else rc = V_STRICT;
        }
    } else { // a folder or image copied by SMP to dest, which registers the copy
        char target[1200];
        snprintf(target, sizeof target, "%s/%s", it->dest, base_name(it->path));
        if (!strcmp(it->source_type, "image")) {
            long long have = 0, want = 0;
            if (is_file(target, &have) && is_file(it->path, &want) && have == want) rc = V_INSTALLED;
        } else {
            char sid[16], sver[24], did[16], dver[24];
            char eboot[1200];
            snprintf(eboot, sizeof eboot, "%s/eboot.bin", target);
            if (!is_file(eboot, NULL)) {
                snprintf(why, wlen, "The copy has no eboot.bin.");
                rc = V_INSTALLED;
            } else if (read_param(it->path, sid, sizeof sid, sver, sizeof sver) ||
                       read_param(target, did, sizeof did, dver, sizeof dver)) {
                snprintf(why, wlen, "The copy's sce_sys/param.json could not be read.");
                rc = V_INSTALLED;
            } else if (strcmp(sid, did) || ver_cmp(sver, dver) != 0 || (it->title_id[0] && strcmp(it->title_id, did))) {
                snprintf(why, wlen, "The copy is not the same game and version.");
                rc = V_INSTALLED;
            } else rc = V_STRICT;
        }
        if (rc != V_NOT_YET && ipath[0] && strcmp(ipath, target)) {
            snprintf(why, wlen, "ShadowMountPlus does not list the game from the copy.");
            rc = V_INSTALLED;
        } else if (rc != V_NOT_YET && !ipath[0]) rc = V_NOT_YET; // not registered yet
        if (rc == V_INSTALLED && !why[0])
            snprintf(why, wlen, "The installation could not be confirmed.");
    }
    resp_free(&r);
    return rc;
}

// ---------- what the title is told ----------

// For a patch or DLC: 0 its base is installed or on its way, 1 it is not but a finished download has it (*base is
// that item), 2 it is not and none has it. Called with g_lock held.
static int base_status_locked(const item *it, int *base) {
    *base = -1;
    if (strcmp(it->kind, "patch") && strcmp(it->kind, "dlc")) return 0;
    if (it->base_installed || it->base_queued || !it->title_id[0]) return 0;
    for (int i = 0; i < g_nitems; i++) {
        const item *o = &g_items[i];
        if (o == it || strcmp(o->title_id, it->title_id) || strcmp(o->kind, "base")) continue;
        if (item_busy(o) || o->state == IS_INSTALLED) return 0;
        if (o->rel == 0 && *base < 0) *base = i;
    }
    return *base >= 0 ? 1 : 2;
}

static void item_json(sbuf *b, const item *it, const caps_t *caps) {
    int base = -1, bs = base_status_locked(it, &base);
    int is_pkg = !strcmp(it->source_type, "pkg");
    int can = (it->state == IS_READY || it->state == IS_FAILED) && (is_pkg || caps->install_source) && !it->partial;
    sb_puts(b, "{\"path\":");
    sb_json_str(b, it->path);
    sb_puts(b, ",\"name\":");
    sb_json_str(b, it->name);
    sb_printf(b, ",\"job_id\":%d,\"source_type\":\"%s\",\"title_id\":", it->job_id, it->source_type);
    sb_json_str(b, it->title_id);
    sb_puts(b, ",\"title_name\":");
    sb_json_str(b, it->title_name[0] ? it->title_name : it->name);
    sb_puts(b, ",\"content_id\":");
    sb_json_str(b, it->content_id);
    sb_printf(b, ",\"kind\":\"%s\",\"version\":", it->kind);
    sb_json_str(b, it->version);
    sb_printf(b, ",\"size\":%lld,\"has_icon\":%s,\"icon_revision\":", it->size, it->has_icon && it->via_smp ? "true" : "false");
    sb_json_str(b, it->icon_rev);
    sb_printf(b, ",\"classified_by\":\"%s\",\"state\":\"%s\",\"error\":", it->via_smp ? "shadowmountplus" : !is_pkg ? "local" : it->title_id[0] ? "package header" : "file name",
              state_names[it->state]);
    sb_json_str(b, it->error);
    sb_puts(b, ",\"note\":");
    sb_json_str(b, it->note);
    sb_printf(b, ",\"progress\":{\"done\":%lld,\"total\":%lld}", (long long)it->done, (long long)it->total);
    sb_puts(b, ",\"destination\":");
    sb_json_str(b, it->dest);
    sb_printf(b, ",\"installed\":%s,\"already_installed\":%s,\"newer_installed\":%s,\"installed_version\":",
              it->installed || it->base_installed ? "true" : "false", it->rel ? "true" : "false", it->rel == 2 ? "true" : "false");
    sb_json_str(b, it->installed_version);
    sb_printf(b, ",\"base_missing\":%s,\"base_path\":", bs ? "true" : "false");
    sb_json_str(b, bs == 1 ? g_items[base].path : "");
    sb_puts(b, ",\"warning\":");
    sb_json_str(b, bs ? "The base game is not installed" : "");
    sb_printf(b, ",\"can_install\":%s,\"via\":\"%s\"", can ? "true" : "false",
              is_pkg ? (it->token[0] || !caps_usable(caps) ? "console" : "shadowmountplus") :
              (it->kraken || caps->kraken ? "kraken" : "shadowmountplus"));
    sb_printf(b, ",\"cleanup\":\"%s\",\"deleted_after_install\":%s,\"confirmed\":%s,\"deleting\":%s,\"partial\":%s,\"kept_reason\":", cleanup_names[it->cleanup],
              it->cleanup == CL_DELETED ? "true" : "false", it->confirmed ? "true" : "false", it->deleting ? "true" : "false",
              it->partial ? "true" : "false");
    sb_json_str(b, it->kept_reason);
    sb_puts(b, "}");
}

static void smp_message(const caps_t *c, char *out, size_t len) {
    if (!c->ok) snprintf(out, len, "Start ShadowMountPlus or Kraken Mount to add folders and images. Packages can still be installed.");
    else if (c->kraken) out[0] = 0;
    else if (!c->pkg_install) snprintf(out, len, "This ShadowMountPlus is too old to install packages. Update ShadowMountPlus.");
    else if (!c->install_source) snprintf(out, len, "This ShadowMountPlus cannot install game folders and images. Update ShadowMountPlus.");
    else out[0] = 0;
}

// The deletions asked for and not yet forgotten, oldest first: "deleting" while one waits or runs, then "done" or "failed" (with
// the reason). jobs: the downloads whose files they are; path: the Install item. Called with g_lock held.
// 1 while a deletion the user asked for is going to take this download's files (waiting or running): the download is not to be started
// again, moved or unlocked meanwhile
int smp_job_deleting(int job_id) {
    int yes = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ndels && !yes; i++)
        if (g_dels[i].state == DS_QUEUED || g_dels[i].state == DS_RUNNING)
            for (int k = 0; k < g_dels[i].njobs && !yes; k++) yes = g_dels[i].jobs[k] == job_id;
    pthread_mutex_unlock(&g_lock);
    return yes;
}

// 1 while a deletion the user asked for is going to take files at or around path (it is queued or running): nothing may be
// downloaded, resumed, moved or unpacked into them meanwhile, or the deletion would take files nobody was asked about. The
// folder of a path that does not exist yet is resolved as far as it exists, so a link to the folder is not a way round.
int smp_path_deleting(const char *path) {
    if (!path || path[0] != '/') return 0;
    char tail[PATH_MAX] = "", resolved[PATH_MAX] = "";
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    for (int up = 0; up < 8 && strcmp(dir, "/"); up++) {
        char real[PATH_MAX];
        if (realpath(dir, real)) {
            snprintf(resolved, sizeof resolved, "%s%s", strcmp(real, "/") ? real : "", tail);
            break;
        }
        char parent[PATH_MAX];
        dir_name(dir, parent, sizeof parent);
        char keep[PATH_MAX];
        snprintf(keep, sizeof keep, "/%s%s", base_name(dir), tail);
        snprintf(tail, sizeof tail, "%s", keep);
        snprintf(dir, sizeof dir, "%s", parent);
    }
    int yes = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ndels && !yes; i++) {
        const del_t *d = &g_dels[i];
        if (d->state != DS_QUEUED && d->state != DS_RUNNING) continue;
        yes = overlaps(path, d->path) || overlaps(path, d->real) || (resolved[0] && (overlaps(resolved, d->path) || overlaps(resolved, d->real)));
    }
    pthread_mutex_unlock(&g_lock);
    return yes;
}

static void deletes_json_locked(sbuf *out) {
    int64_t now = now_ms();
    int first = 1;
    sb_puts(out, "[");
    for (int i = 0; i < g_ndels; i++) {
        const del_t *d = &g_dels[i];
        // A finished one stays a while; one that did not end before the service stopped stays while what it left is still there
        if ((d->state == DS_DONE || d->state == DS_FAILED) && now - d->done_ms > DEL_KEEP_MS && !(!strcmp(d->code, "interrupted") && pend_find_locked(d->path) >= 0))
            continue;
        sb_puts(out, first ? "{\"epoch\":" : ",{\"epoch\":");
        first = 0;
        sb_printf(out, "%d,\"id\":%d,\"state\":\"%s\",\"kind\":\"%s\",\"name\":", g_del_epoch, d->id,
                  d->state == DS_QUEUED || d->state == DS_RUNNING ? "deleting" : d->state == DS_DONE ? "done" : "failed", d->kind ? "job" : "item");
        sb_json_str(out, d->name);
        sb_puts(out, ",\"path\":");
        sb_json_str(out, d->kind ? "" : d->key);
        sb_printf(out, ",\"jobs\":[");
        for (int k = 0; k < d->njobs; k++) sb_printf(out, k ? ",%d" : "%d", d->jobs[k]);
        sb_printf(out, "],\"freed\":%lld,\"removed_jobs\":%d,\"error\":", d->freed, d->removed_jobs);
        sb_json_str(out, d->error);
        sb_printf(out, ",\"code\":\"%s\"}", d->code);
    }
    sb_puts(out, "]");
}

void smp_installs_json(sbuf *out) {
    int autoi = 0, del = 0;
    char dest[1024];
    dl_install_settings_get(&autoi, &del, dest, sizeof dest);
    pthread_mutex_lock(&g_lock);
    g_asked_ms = now_ms(); // the title is looking: keep the queue and the current job fresh
    caps_t c = g_caps;
    char msg[300];
    smp_message(&c, msg, sizeof msg);
    sb_printf(out, "{\"ok\":true,\"revision\":%u,\"smp\":{\"available\":%s,\"version\":", g_revision, c.ok ? "true" : "false");
    sb_json_str(out, c.version);
    sb_puts(out, ",\"mounter\":");
    sb_json_str(out, c.kraken ? "kraken" : c.ok ? "shadowmountplus" : "");
    sb_printf(out, ",\"pkg_install\":%s,\"install_game_source\":%s,\"error\":", c.pkg_install ? "true" : "false", c.install_source ? "true" : "false");
    sb_json_str(out, c.error);
    sb_puts(out, ",\"message\":");
    sb_json_str(out, msg);
    sb_printf(out, "},\"settings\":{\"auto_install\":%s,\"delete_after_install\":%s,\"install_destination\":", autoi ? "true" : "false",
              del ? "true" : "false");
    sb_json_str(out, dest);
    sb_puts(out, "},\"items\":[");
    int first = 1, installing = 0;
    for (int i = 0; i < g_nitems; i++) {
        if (!first) sb_puts(out, ",");
        first = 0;
        item_json(out, &g_items[i], &c);
        installing += item_busy(&g_items[i]);
    }
    sb_printf(out, "],\"installing\":%d,\"queue\":", installing);
    if (!g_queue.valid || !caps_usable(&c)) sb_puts(out, "null");
    else {
        sb_printf(out, "{\"running\":%s,\"completed\":%d,\"total\":%d,\"entries\":[", g_queue.running ? "true" : "false", g_queue.completed, g_queue.total);
        for (int i = 0; i < g_queue.n; i++) {
            const qentry *q = &g_queue.e[i];
            sb_puts(out, i ? ",{\"path\":" : "{\"path\":");
            sb_json_str(out, q->path);
            sb_puts(out, ",\"title_id\":");
            sb_json_str(out, q->title_id);
            sb_puts(out, ",\"title_name\":");
            sb_json_str(out, q->title_name);
            sb_printf(out, ",\"kind\":\"%s\",\"version\":", q->kind);
            sb_json_str(out, q->version);
            sb_printf(out, ",\"size\":%lld,\"has_icon\":%s,\"icon_revision\":", q->size, q->has_icon ? "true" : "false");
            sb_json_str(out, q->icon_rev);
            sb_puts(out, "}");
        }
        sb_puts(out, "]}");
    }
    sb_puts(out, ",\"current\":");
    if (!g_cur.valid || !caps_usable(&c) || !g_cur.state[0] || !strcmp(g_cur.state, "idle")) sb_puts(out, "null");
    else {
        const curjob *j = &g_cur;
        sb_printf(out, "{\"job_id\":%lld,\"state\":\"%s\",\"operation\":\"%s\",\"active\":%s,\"cancellable\":%s,\"title_id\":", j->job_id,
                  j->state, j->operation, j->active ? "true" : "false", j->cancellable ? "true" : "false");
        sb_json_str(out, j->title_id);
        sb_puts(out, ",\"title_name\":");
        sb_json_str(out, j->title_name);
        sb_printf(out, ",\"package_kind\":\"%s\",\"source_type\":\"%s\",\"source\":", j->package_kind, j->source_type);
        sb_json_str(out, j->source);
        sb_puts(out, ",\"destination\":");
        sb_json_str(out, j->destination);
        sb_printf(out, ",\"total_bytes\":%lld,\"processed_bytes\":%lld,\"progress_percent\":%.1f,\"speed\":%lld,\"elapsed_ms\":%lld,"
                       "\"result_status\":%d,\"error\":",
                  j->total, j->processed, j->percent, j->speed, j->elapsed_ms, j->result_status);
        sb_json_str(out, j->error);
        sb_puts(out, "}");
    }
    sb_puts(out, ",\"deletes\":");
    deletes_json_locked(out);
    sb_puts(out, "}");
    pthread_mutex_unlock(&g_lock);
}

static void now_plus(struct timespec *ts, int ms) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    long long ns = (long long)tv.tv_usec * 1000 + (long long)(ms % 1000) * 1000000;
    ts->tv_sec = tv.tv_sec + ms / 1000 + (time_t)(ns / 1000000000);
    ts->tv_nsec = (long)(ns % 1000000000);
}

// The drives and where a game folder or image would go. The worker keeps them up to date; the first call after a
// pause waits a moment for a fresh list.
void smp_destinations_json(sbuf *out, int fresh) {
    char selected[1024];
    dl_install_settings_get(NULL, NULL, selected, sizeof selected);
    pthread_mutex_lock(&g_lock);
    g_asked_ms = now_ms();
    int refreshed = !fresh;
    if (g_started && (fresh || !g_dests_ok || now_ms() - g_dests_ms > dests_ttl_ms())) {
        g_dests_want = 1;
        pthread_cond_signal(&g_cv);
        int64_t before = g_dests_ms;
        struct timespec ts;
        now_plus(&ts, 2500);
        while (g_dests_ms == before && pthread_cond_timedwait(&g_fresh_cv, &g_lock, &ts) == 0) {}
        refreshed = g_dests_ms != before;
    }
    int has = 0;
    for (int i = 0; i < g_ndests; i++) has |= !strcmp(g_dests[i].path, selected);
    sb_printf(out, "{\"ok\":true,\"available\":%s,\"selected\":", g_caps.ok && g_dests_ok ? "true" : "false");
    sb_json_str(out, has || !g_ndests ? selected : g_dests[0].path);
    sb_puts(out, ",\"destinations\":[");
    for (int i = 0; i < g_ndests; i++) {
        const dest_t *d = &g_dests[i];
        sb_puts(out, i ? ",{\"id\":" : "{\"id\":");
        sb_json_str(out, d->root);
        sb_puts(out, ",\"label\":");
        sb_json_str(out, d->label);
        sb_puts(out, ",\"path\":");
        sb_json_str(out, d->path);
        if (refreshed && g_caps.ok && g_caps.add_manual && d->image_ready) {
            char folder[1024];
            image_folder(d->root, folder, sizeof folder);
            sb_puts(out, ",\"image_path\":");
            sb_json_str(out, folder);
        }
        sb_printf(out, ",\"exists\":%s,\"free\":%lld,\"total\":%lld,\"read_only\":%s}", d->exists ? "true" : "false", d->free, d->total,
                  d->read_only ? "true" : "false");
    }
    sb_puts(out, "]}");
    pthread_mutex_unlock(&g_lock);
}

// ---------- accepting an install ----------

typedef struct {
    int http;
    char code[24], error[300], base_path[1024];
    int needs_confirmation, offer_base;
} refusal;

static void refuse(refusal *r, int http, const char *code, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void refuse(refusal *r, int http, const char *code, const char *fmt, ...) {
    r->http = http;
    snprintf(r->code, sizeof r->code, "%s", code);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->error, sizeof r->error, fmt, ap);
    va_end(ap);
}

// Is path (a real path) in the output of a finished job? *root gets that output. Refuses what is not in one, and
// what is in one that still has work going on (downloading, unpacking, moving).
static int locate(const char *path, char *real, size_t rl, char *root, size_t rootl, refusal *r) {
    char rp[PATH_MAX];
    if (!path[0] || path[0] != '/' || !realpath(path, rp)) {
        int gone = 0;
        pthread_mutex_lock(&g_lock);
        item *it = path[0] ? find_item_locked(path) : NULL;
        gone = it && it->cleanup == CL_DELETED;
        pthread_mutex_unlock(&g_lock);
        if (gone) refuse(r, 409, "removed", "This was installed and its files were removed.");
        else refuse(r, 404, "missing", "That file is no longer there.");
        return -1;
    }
    snprintf(real, rl, "%s", rp);
    int n = 0;
    dl_output *o = dl_outputs(&n);
    int found = -1, busy = -1;
    for (int i = 0; o && i < n; i++) {
        char rr[PATH_MAX];
        if (!realpath(o[i].root, rr) || !inside(rr, rp)) continue;
        if (found < 0) found = i;
        for (int k = 0; k < n; k++)
            if (!strcmp(o[k].root, o[i].root) && !o[k].ready && busy < 0) busy = k;
        if (busy >= 0) break;
    }
    char kept[1800] = "";
    if (found < 0) { // no job of the Downloads list: a kept output (what stays on the Install screen) may hold it
        pthread_mutex_lock(&g_lock);
        known_t *known = malloc((size_t)(g_nknown ? g_nknown : 1) * sizeof *known);
        int nknown = known ? g_nknown : 0;
        if (known) memcpy(known, g_known, (size_t)nknown * sizeof *known);
        pthread_mutex_unlock(&g_lock);
        for (int k = 0; k < nknown && !kept[0]; k++) {
            char rr[PATH_MAX];
            if (realpath(known[k].root, rr) && inside(rr, rp)) snprintf(kept, sizeof kept, "%s", known[k].root);
        }
        free(known);
    }
    int rc = 0;
    if (found < 0 && !kept[0]) {
        refuse(r, 403, "not_a_download", "That is not part of a finished download.");
        rc = -1;
    } else if (busy >= 0) {
        refuse(r, 409, "busy", "This download is not ready to install. %s", o[busy].busy);
        rc = -1;
    } else snprintf(root, rootl, "%s", found >= 0 ? o[found].root : kept);
    free(o);
    return rc;
}

static void push_action_locked(int type, const char *path, const char *dest) {
    if (g_nactions == MAX_ACTIONS) return;
    action_t *a = &g_actions[g_nactions++];
    a->type = type;
    snprintf(a->path, sizeof a->path, "%s", path ? path : "");
    snprintf(a->dest, sizeof a->dest, "%s", dest ? dest : "");
    pthread_cond_signal(&g_cv);
}

static void space_check_text(char *out, size_t len, const char *where, long long need, long long have) {
    char n[24], h[24];
    size_text(need, n, sizeof n);
    size_text(have, h, sizeof h);
    if (where) snprintf(out, len, "There is not enough room on %s. This needs about %s and %s is free.", where, n, h);
    else snprintf(out, len, "There is not enough room on the console to install this. It needs about %s and %s is free.", n, h);
}

// 1 GiB and 5 % on top of what the install takes.
static long long with_margin(long long size) { return size + size / 20 + GIB; }

// The drive a game folder or image goes to: dest (or the saved choice) must be one of the listed drives.
static int pick_dest(const char *want, dest_t *out, refusal *r) {
    char saved[1024];
    dl_install_settings_get(NULL, NULL, saved, sizeof saved);
    const char *w = want && want[0] ? want : saved;
    pthread_mutex_lock(&g_lock);
    int found = 0;
    for (int i = 0; i < g_ndests && !found; i++)
        if (!strcmp(g_dests[i].path, w) && !g_dests[i].read_only) *out = g_dests[i], found = 1;
    int known = g_dests_ok;
    pthread_mutex_unlock(&g_lock);
    if (found) return 0;
    refuse(r, 400, known ? "destination" : "no_drives", known ? "Choose one of the listed drives." : "The drives could not be listed. Try again in a moment.");
    return -1;
}

// Checks everything that can be checked before the work starts, and hands the work to the worker. 0 when accepted.
// An accepted install shows as "starting" at once. out gets nothing: the caller says what happened.
static int add_checked(const char *path, const char *dest_arg, int confirm, int base_first, int auto_run, refusal *r) {
    caps_t caps;
    caps_copy(&caps);
    char real[PATH_MAX], root[1800];
    if (locate(path, real, sizeof real, root, sizeof root, r)) return -1;
    const int cut = !confirm && ends_with(real, ".pkg") && pkg_end_missing(real);
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(path);
    if (!it || strcmp(it->root, root)) {
        pthread_mutex_unlock(&g_lock);
        struct stat st;
        char eboot[PATH_MAX + 16];
        snprintf(eboot, sizeof eboot, "%s/eboot.bin", real);
        int game = (!lstat(real, &st) && S_ISDIR(st.st_mode) && !lstat(eboot, &st)) || smp_image_name(real);
        if (game && !(caps.ok && caps.install_source)) refuse(r, 409, "needs_smp", "Installing game folders and images needs ShadowMountPlus or Kraken Mount.");
        else refuse(r, 404, "not_installable", "This is not something that can be installed.");
        return -1;
    }
    int rc = -1;
    int is_pkg = !strcmp(it->source_type, "pkg");
    if (item_busy(it)) refuse(r, 409, "in_progress", "This is already being installed.");
    else if (it->cleanup == CL_DELETED) refuse(r, 409, "removed", "This was installed and its files were removed.");
    else if (item_deleting_locked(it)) refuse(r, 409, "deleting", "The downloaded files are being deleted.");
    else if (it->partial) refuse(r, 409, "partial", "Some of its files were deleted, so it is not complete. Delete the downloaded files, then download it again.");
    else if (!is_pkg && !caps.ok) refuse(r, 409, "needs_smp", "Installing game folders and images needs ShadowMountPlus or Kraken Mount.");
    else if (!is_pkg && !caps.install_source) refuse(r, 409, "needs_smp", "Installing game folders and images needs ShadowMountPlus. The version that runs cannot do it: update it.");
    else if (!confirm && (it->rel || it->state == IS_INSTALLED)) {
        r->needs_confirmation = 1;
        if (it->rel == 2)
            refuse(r, 409, "older", "A newer version%s%s is already installed. Installing this older one needs your confirmation.%s",
                   it->installed_version[0] ? " " : "", it->installed_version, cut ? " " PKG_END_CUT : "");
        else refuse(r, 409, "already_installed", "Already installed.%s", cut ? " " PKG_END_CUT : "");
    } else {
        int base = -1, bs = base_status_locked(it, &base);
        if (bs == 2) refuse(r, 409, "base_missing", "The base game is not installed.");
        else if (bs == 1 && !base_first) {
            refuse(r, 409, "base_missing", "The base game is not installed.");
            r->offer_base = 1;
            snprintf(r->base_path, sizeof r->base_path, "%s", g_items[base].path);
        } else if (cut) {
            r->needs_confirmation = 1;
            refuse(r, 409, "incomplete", "%s", PKG_END_CUT);
        } else rc = 0;
        if (rc == 0 && bs == 1) snprintf(r->base_path, sizeof r->base_path, "%s", g_items[base].path);
    }
    long long size = it->size;
    char dest_path[1024] = "";
    pthread_mutex_unlock(&g_lock);
    if (rc) return -1;
    rc = -1;
    // Room: a package takes its size on the console's own storage (it stays on its drive until it is deleted); a folder
    // or image takes its size on the chosen drive.
    if (is_pkg) {
        long long have = plat_free_space("/user");
        if (have >= 0 && have < with_margin(size)) {
            char text[300];
            space_check_text(text, sizeof text, NULL, with_margin(size), have);
            refuse(r, 507, "space", "%s", text);
            return -1;
        }
    } else {
        dest_t d;
        memset(&d, 0, sizeof d);
        if (pick_dest(dest_arg, &d, r)) return -1;
        if (d.free >= 0 && d.free < with_margin(size)) {
            char text[300];
            space_check_text(text, sizeof text, d.label, with_margin(size), d.free);
            refuse(r, 507, "space", "%s", text);
            return -1;
        }
        snprintf(dest_path, sizeof dest_path, "%s", d.path);
        dl_install_settings(-1, -1, d.path); // the last choice is the next one's default
    }
    // The base first when asked: it is accepted ahead of this one, and fails this one with it.
    char base_path[1024];
    snprintf(base_path, sizeof base_path, "%s", r->base_path);
    memset(r, 0, sizeof *r);
    if (base_path[0]) {
        refusal br;
        memset(&br, 0, sizeof br);
        if (add_checked(base_path, NULL, 0, 0, auto_run, &br)) {
            *r = br;
            snprintf(r->error, sizeof r->error, "The base game could not be started first. %s", br.error);
            return -1;
        }
    }
    pthread_mutex_lock(&g_lock);
    it = find_item_locked(path);
    int deleting_now = it && item_deleting_locked(it);
    if (!it || item_busy(it) || deleting_now) {
        pthread_mutex_unlock(&g_lock);
        if (deleting_now) refuse(r, 409, "deleting", "The downloaded files are being deleted.");
        else refuse(r, 409, "in_progress", "This is already being installed.");
        return -1;
    }
    if (g_nactions >= MAX_ACTIONS) {
        pthread_mutex_unlock(&g_lock);
        refuse(r, 409, "busy", "The install queue is busy. Try again shortly.");
        return -1;
    }
    // A second fast copy can replace the only Files status before the
    // worker has observed completion of the first.
    if (!is_pkg && caps.kraken) {
        for (int i = 0; i < g_nitems; ++i) {
            const item *other = &g_items[i];
            if (other->kraken && item_busy(other) && !other->verifying) {
                pthread_mutex_unlock(&g_lock);
                refuse(r, 409, "busy", "Wait for the current Kraken Mount copy to finish.");
                return -1;
            }
        }
    }
    it->kraken = !is_pkg && caps.kraken;
    memset(&it->copy, 0, sizeof it->copy);
    it->state = IS_STARTING;
    it->error[0] = it->note[0] = 0;
    it->kept_reason[0] = 0;
    it->cleanup = CL_OFF;
    it->confirmed = 0;
    it->cancel_requested = 0;
    it->token[0] = 0;
    it->smp_job = 0;
    it->queued_in_smp = 0;
    it->verifying = 0;
    it->ok_evidence = 0;
    it->copy_runnable = 0;
    it->was_head = it->q_ahead = 0;
    it->settle_size = it->settle_since_ms = 0;
    it->done = it->total = 0;
    snprintf(it->dest, sizeof it->dest, "%s", dest_path);
    g_revision++;
    push_action_locked(ACT_INSTALL, path, dest_path);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

static void refusal_json(sbuf *out, const refusal *r) {
    sb_puts(out, "{\"ok\":false,\"error\":");
    sb_json_str(out, r->error);
    sb_printf(out, ",\"code\":\"%s\",\"needs_confirmation\":%s,\"offer_base_first\":%s,\"base_path\":", r->code,
              r->needs_confirmation ? "true" : "false", r->offer_base ? "true" : "false");
    sb_json_str(out, r->base_path);
    sb_puts(out, "}");
}

// POST /api/installs/add: returns the HTTP status; out gets the answer.
int smp_add(const char *path, const char *dest, int confirm, int base_first, sbuf *out) {
    refusal r;
    memset(&r, 0, sizeof r);
    if (add_checked(path, dest, confirm, base_first, 0, &r)) {
        refusal_json(out, &r);
        return r.http ? r.http : 409;
    }
    caps_t caps;
    caps_copy(&caps);
    sb_puts(out, "{\"ok\":true,\"state\":\"starting\",\"path\":");
    sb_json_str(out, path);
    sb_printf(out, ",\"via\":\"%s\"}", caps_usable(&caps) ? "shadowmountplus" : caps.kraken && !ends_with(path, ".pkg") ? "kraken" : "console");
    return 200;
}

// ---------- keeping the queue and the current job up to date ----------

static void parse_queue_locked(const char *body) {
    g_queue.valid = 1;
    g_queue.running = jbool(body, "queue_running");
    g_queue.completed = (int)jint(body, "queue_completed", 0);
    g_queue.total = (int)jint(body, "queue_total", 0);
    g_queue.n = 0;
    for (const char *e = json_array_first(json_find(body, "entries")); e && g_queue.n < 32; e = json_array_next(e)) {
        qentry *q = &g_queue.e[g_queue.n++];
        memset(q, 0, sizeof *q);
        jstr(e, "path", q->path, sizeof q->path);
        jstr(e, "title_id", q->title_id, sizeof q->title_id);
        jstr(e, "title_name", q->title_name, sizeof q->title_name);
        jstr(e, "kind", q->kind, sizeof q->kind);
        if (!q->kind[0]) snprintf(q->kind, sizeof q->kind, "unknown");
        jstr(e, "version", q->version, sizeof q->version);
        jstr(e, "icon_revision", q->icon_rev, sizeof q->icon_rev);
        q->size = jint(e, "size_bytes", 0);
        q->has_icon = jbool(e, "has_icon");
    }
}

static void parse_job(const char *body, curjob *j) {
    memset(j, 0, sizeof *j);
    j->valid = 1;
    jstr(body, "state", j->state, sizeof j->state);
    jstr(body, "operation", j->operation, sizeof j->operation);
    jstr(body, "title_id", j->title_id, sizeof j->title_id);
    jstr(body, "title_name", j->title_name, sizeof j->title_name);
    jstr(body, "package_kind", j->package_kind, sizeof j->package_kind);
    jstr(body, "source_type", j->source_type, sizeof j->source_type);
    jstr(body, "source", j->source, sizeof j->source);
    jstr(body, "destination", j->destination, sizeof j->destination);
    jstr(body, "result_error", j->error, sizeof j->error);
    j->job_id = jint(body, "job_id", 0);
    j->total = jint(body, "total_bytes", 0);
    j->processed = jint(body, "processed_bytes", 0);
    j->speed = jint(body, "speed_bytes_per_second", 0);
    j->elapsed_ms = jint(body, "elapsed_ms", 0);
    const char *pp = json_find(body, "progress_percent");
    j->percent = pp ? strtod(pp, NULL) : 0;
    j->active = jbool(body, "active");
    j->cancellable = jbool(body, "cancellable");
    j->result_status = (int)jint(body, "result_status", 0);
}

static int fetch_queue(void) {
    smp_resp r;
    smp_post("packages/queue", "{\"action\":\"status\"}", &r);
    int ok = r.ok && r.body.data;
    if (ok) {
        pthread_mutex_lock(&g_lock);
        parse_queue_locked(r.body.data);
        g_revision++;
        pthread_mutex_unlock(&g_lock);
    }
    resp_free(&r);
    return ok;
}

// The storage job with this id, or the current/last one (id 0). 1 when SMP answered.
static int fetch_job(long long id, curjob *out) {
    char req[64];
    snprintf(req, sizeof req, id ? "{\"job_id\":%lld}" : "{}", id);
    smp_resp r;
    smp_post("games/storage/status", req, &r);
    int ok = r.ok && r.body.data;
    if (ok) parse_job(r.body.data, out);
    resp_free(&r);
    return ok;
}

// Starts the package queue. The job id goes to the items that are waiting in it.
static void start_queue(void) {
    smp_resp r;
    smp_post("packages/queue", "{\"action\":\"start\"}", &r);
    if (r.ok && r.body.data) {
        long long job = jint(r.body.data, "job_id", 0);
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_nitems; i++)
            if (g_items[i].queued_in_smp && !g_items[i].smp_job) g_items[i].smp_job = job, g_items[i].q_completed_seen = 0;
        g_revision++;
        pthread_mutex_unlock(&g_lock);
    } else if (r.http && r.http != 409) plat_log("installs: SMP would not start the queue: %s", r.error);
    resp_free(&r);
}

static void item_set_failed(const char *path, const char *msg) {
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(path);
    if (it) {
        it->state = IS_FAILED;
        snprintf(it->error, sizeof it->error, "%s", msg);
        it->queued_in_smp = 0;
        g_revision++;
    }
    pthread_mutex_unlock(&g_lock);
    plat_log("installs: %s failed: %s", path, msg);
}

static void roots_dirty_locked(const char *root) {
    for (int i = 0; i < g_nroots; i++)
        if (!strcmp(g_roots[i].path, root)) g_roots[i].dirty++;
}

static void roots_dirty(const char *root) {
    pthread_mutex_lock(&g_lock);
    roots_dirty_locked(root);
    pthread_mutex_unlock(&g_lock);
}

// A download finished successfully and wrote its file at path (dl.c tells this once it is downloaded and, if it unpacks, unpacked;
// never when it is accepted, cancelled or fails): what an earlier deletion left at that path or inside it is written over, so the notes
// that files there are only partly left are dropped (and the items listed again). Notes around path stay: one new file in a folder
// that was partly deleted does not bring back what is missing from it, and the folder stays partial until the rest is deleted. A
// deletion that is running keeps its own note.
void smp_output_renewed(const char *path) {
    if (!path || path[0] != '/') return;
    char real[PATH_MAX];
    if (!realpath(path, real)) real[0] = 0;
    int dropped = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = g_npend - 1; i >= 0; i--)
        if (!g_pend[i].live && (inside(path, g_pend[i].path) || (real[0] && inside(real, g_pend[i].path)))) {
            for (int k = 0; k < g_nitems; k++)
                if (overlaps(g_items[k].path, g_pend[i].path)) roots_dirty_locked(g_items[k].root);
            pend_drop_locked(i);
            dropped = 1;
        }
    pthread_mutex_unlock(&g_lock);
    if (dropped) known_flush();
}

// The worker's part of an install that was accepted.
static void run_install(const char *path) {
    item *snap = malloc(sizeof *snap);
    if (!snap) return;
    pthread_mutex_lock(&g_lock);
    item *live = find_item_locked(path);
    int go = live && live->state == IS_STARTING;
    if (go) *snap = *live;
    pthread_mutex_unlock(&g_lock);
    if (!go) {
        free(snap);
        return;
    }
    item *it = snap;
    caps_refresh();
    caps_t caps;
    caps_copy(&caps);
    char msg[320];
    if (!strcmp(it->source_type, "pkg")) {
        if (caps_usable(&caps)) {
            long long have = plat_free_space("/user");
            if (have >= 0 && have < with_margin(it->size)) {
                space_check_text(msg, sizeof msg, NULL, with_margin(it->size), have);
                item_set_failed(path, msg);
                free(snap);
                return;
            }
            sbuf req;
            sb_init(&req);
            sb_puts(&req, "{\"action\":\"add\",\"path\":");
            sb_json_str(&req, path);
            sb_puts(&req, "}");
            smp_resp r;
            smp_post("packages/queue", req.data, &r);
            sb_free(&req);
            int dup = !r.ok && !strcmp(r.reason, "pkg_queued"); // it is in the queue already: fine
            if (!r.ok && !dup) {
                say_refusal(&r, msg, sizeof msg);
                item_set_failed(path, msg);
            } else {
                int running = 0;
                pthread_mutex_lock(&g_lock);
                if (r.ok && r.body.data) parse_queue_locked(r.body.data);
                running = g_queue.running;
                item *x = find_item_locked(path);
                if (x && x->state == IS_STARTING) {
                    x->state = IS_QUEUED;
                    x->queued_in_smp = 1;
                    x->q_completed_seen = g_queue.completed;
                    if (running && g_cur.valid && g_cur.active) x->smp_job = g_cur.job_id;
                }
                g_revision++;
                pthread_mutex_unlock(&g_lock);
                if (!running) start_queue();
            }
            resp_free(&r);
        } else { // no ShadowMountPlus: the console's own installer, pulling the file from this server
            char token[33] = "", err[300] = "";
            inst_source src = {.kind = "file", .link = (char *)path, .local = 1};
            snprintf(src.name, sizeof src.name, "%s", it->name);
            sbuf out;
            sb_init(&out);
            if (iq_add(&src, "", token, &out) != 200) {
                if (out.data) jstr(out.data, "error", err, sizeof err);
                item_set_failed(path, err[0] ? err : "The install could not be started.");
            } else {
                pthread_mutex_lock(&g_lock);
                item *x = find_item_locked(path);
                if (x) {
                    x->state = IS_QUEUED;
                    snprintf(x->token, sizeof x->token, "%s", token);
                    x->total = it->size;
                    g_revision++;
                }
                pthread_mutex_unlock(&g_lock);
            }
            sb_free(&out);
        }
        free(snap);
        return;
    }
    // A game folder or image: copied to the homebrew folder of the chosen drive.
    dests_refresh();
    dest_t d;
    memset(&d, 0, sizeof d);
    int have = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ndests; i++)
        if (!strcmp(g_dests[i].path, it->dest) && !g_dests[i].read_only) d = g_dests[i], have = 1;
    pthread_mutex_unlock(&g_lock);
    if (!have) {
        item_set_failed(path, "That drive is not available any more.");
    } else if (d.free >= 0 && d.free < with_margin(it->size)) {
        space_check_text(msg, sizeof msg, d.label, with_margin(it->size), d.free);
        item_set_failed(path, msg);
    } else if (it->kraken != caps.kraken || !caps.install_source) {
        item_set_failed(path, "The active mounter changed. Refresh and try again.");
    } else if (!strcmp(it->source_type, "folder") && make_runnable(it->folder, it->root, it->path, msg, sizeof msg)) {
        item_set_failed(path, msg); // an image is copied as it is
    } else if (it->kraken) {
        char target[1200];
        struct stat st;
        const char *name = base_name(path);
        if (!name[0] || name[0] == '.' || snprintf(target, sizeof target, "%s/%s", d.path, name) >= (int)sizeof target ||
            lstat(path, &st) || !(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode))) {
            item_set_failed(path, "Check the downloaded source and drive.");
        } else if (!km_copy_start(path, d.path, target, msg, sizeof msg)) {
            item_set_failed(path, msg);
        } else {
            pthread_mutex_lock(&g_lock);
            item *x = find_item_locked(path);
            if (x && x->state == IS_STARTING) {
                x->state = IS_INSTALLING;
                x->total = it->size;
                x->next_check_ms = 0;
                g_revision++;
            }
            pthread_mutex_unlock(&g_lock);
        }
    } else {
        int made = 1;
        if (!d.exists) { // the drive's homebrew folder is made when something goes there first
            sbuf req;
            sb_init(&req);
            sb_puts(&req, "{\"path\":");
            sb_json_str(&req, d.root);
            sb_puts(&req, ",\"name\":\"homebrew\"}");
            smp_resp r;
            smp_post("files/mkdir", req.data, &r);
            sb_free(&req);
            if (!r.ok) {
                snprintf(msg, sizeof msg, "The homebrew folder could not be made on %s.", d.label);
                item_set_failed(path, msg);
                made = 0;
            }
            resp_free(&r);
        }
        if (made) {
            sbuf req;
            sb_init(&req);
            sb_puts(&req, "{\"path\":");
            sb_json_str(&req, path);
            sb_puts(&req, ",\"destination_dir\":");
            sb_json_str(&req, d.path);
            sb_puts(&req, "}");
            smp_resp r;
            smp_post("sources/install", req.data, &r);
            sb_free(&req);
            if (r.ok && r.body.data) {
                long long job = jint(r.body.data, "job_id", 0);
                pthread_mutex_lock(&g_lock);
                item *x = find_item_locked(path);
                if (x && x->state == IS_STARTING) {
                    x->state = IS_INSTALLING;
                    x->smp_job = job;
                    x->total = it->size;
                    if (g_cur.valid && g_cur.job_id == job) g_cur.valid = 0; // an older job's status is not this one's
                }
                g_revision++;
                pthread_mutex_unlock(&g_lock);
            } else {
                say_refusal(&r, msg, sizeof msg);
                item_set_failed(path, msg);
            }
            resp_free(&r);
        }
    }
    free(snap);
}

// Does the job SMP is working on belong to an install of ours? Called with g_lock held.
static int cur_job_is_ours_locked(const item *only) {
    if (!g_cur.valid || !g_cur.active) return 0;
    for (int i = 0; i < g_nitems; i++) {
        const item *o = &g_items[i];
        if ((only && o != only) || !item_busy(o) || o->verifying) continue;
        if ((o->smp_job && o->smp_job == g_cur.job_id) || (g_cur.source[0] && !strcmp(g_cur.source, o->path))) return 1;
    }
    return 0;
}

// Stops what belongs to the item, and nothing else: a job that SMP runs for another reason, or the next package of a
// batch whose entry for this one has finished, is left alone.
static void run_cancel(const char *path) {
    pthread_mutex_lock(&g_lock);
    item *it = path[0] ? find_item_locked(path) : NULL;
    int remove_one = 0;      // take it out of SMP's queue
    long long job = 0;       // cancel this SMP job
    int clear_ours = 0;      // cancel everything of ours that waits in SMP's queue
    char tokens[16][33];     // stop these installs of the console's own installer
    int ntok = 0;
    char waiting[32][1024];  // ours that wait in SMP's queue
    int nwaiting = 0;
    if (it && it->state == IS_STARTING) {
        it->state = IS_READY;
        snprintf(it->note, sizeof it->note, "Cancelled.");
    } else if (it) {
        int head = it->queued_in_smp && g_queue.running && g_queue.n && !strcmp(g_queue.e[0].path, path);
        if (it->token[0] && !it->verifying) {
            snprintf(tokens[ntok++], sizeof tokens[0], "%s", it->token);
            it->cancel_requested = 1;
        } else if (it->state == IS_QUEUED && it->queued_in_smp && !head) {
            remove_one = 1;
            it->cancel_requested = 1;
        } else if (it->verifying || !item_busy(it)) {
            // nothing of it runs any more (it left the queue, or it is not being installed): there is nothing to stop
        } else if (strcmp(it->source_type, "pkg")) { // a folder or image: the SMP job it started is its own
            if (it->smp_job) job = it->smp_job;
            it->cancel_requested = 1;
        } else if (head && cur_job_is_ours_locked(it)) {
            job = it->smp_job && it->smp_job == g_cur.job_id ? it->smp_job : g_cur.job_id;
            it->cancel_requested = 1;
        }
    } else if (!path[0]) { // everything of ours: what runs and what waits
        if (cur_job_is_ours_locked(NULL)) job = g_cur.job_id;
        for (int i = 0; i < g_nitems; i++) {
            item *o = &g_items[i];
            if (!item_busy(o) || o->verifying || o->kraken) continue;
            o->cancel_requested = 1;
            if (o->token[0] && ntok < 16) snprintf(tokens[ntok++], sizeof tokens[0], "%s", o->token);
            else if (!o->token[0] && !strcmp(o->source_type, "pkg") && o->queued_in_smp && o->state == IS_QUEUED && nwaiting < 32)
                snprintf(waiting[nwaiting++], sizeof waiting[0], "%s", o->path);
            else if (!o->token[0] && strcmp(o->source_type, "pkg") && o->smp_job && o->smp_job != job) {
                // a folder or image job runs next to the package queue: its own job is cancelled with the rest (below)
                clear_ours = 1;
            }
        }
    }
    // the SMP jobs of folders and images, for everything
    long long folder_jobs[8];
    int nfolder = 0;
    if (!path[0] && clear_ours)
        for (int i = 0; i < g_nitems && nfolder < 8; i++)
            if (item_busy(&g_items[i]) && !g_items[i].token[0] && strcmp(g_items[i].source_type, "pkg") && g_items[i].smp_job &&
                g_items[i].smp_job != job)
                folder_jobs[nfolder++] = g_items[i].smp_job;
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    if (remove_one) {
        sbuf req;
        sb_init(&req);
        sb_puts(&req, "{\"action\":\"remove\",\"path\":");
        sb_json_str(&req, path);
        sb_puts(&req, "}");
        smp_resp r;
        smp_post("packages/queue", req.data, &r);
        sb_free(&req);
        resp_free(&r);
    }
    for (int i = 0; i < nwaiting; i++) { // only ours: the user's own entries in SMP's queue stay
        sbuf req;
        sb_init(&req);
        sb_puts(&req, "{\"action\":\"remove\",\"path\":");
        sb_json_str(&req, waiting[i]);
        sb_puts(&req, "}");
        smp_resp r;
        smp_post("packages/queue", req.data, &r);
        sb_free(&req);
        resp_free(&r);
    }
    for (int i = 0; i <= nfolder; i++) {
        long long id = i < nfolder ? folder_jobs[i] : job;
        if (!id) continue;
        char req[64];
        snprintf(req, sizeof req, "{\"job_id\":%lld}", id);
        smp_resp r;
        smp_post("games/storage/cancel", req, &r);
        resp_free(&r);
    }
    for (int i = 0; i < ntok; i++) iq_remove(tokens[i], 1);
}

// POST /api/installs/cancel: path names one item; none cancels the install that runs and everything waiting.
int smp_cancel(const char *path, sbuf *out) {
    if (path[0]) {
        pthread_mutex_lock(&g_lock);
        item *target = find_item_locked(path);
        int known = target != NULL;
        int kraken = target && target->kraken && item_busy(target);
        pthread_mutex_unlock(&g_lock);
        if (kraken) {
            sb_puts(out, "{\"ok\":false,\"error\":\"Manage this copy in Kraken Mount under Files.\"}");
            return 409;
        }
        if (!known) {
            sb_puts(out, "{\"ok\":false,\"error\":\"That is not something that is being installed.\"}");
            return 404;
        }
    }
    pthread_mutex_lock(&g_lock);
    push_action_locked(ACT_CANCEL, path, NULL);
    pthread_mutex_unlock(&g_lock);
    sb_puts(out, "{\"ok\":true}");
    return 200;
}

// Lists every kept output again (their installed state changes while the title waits). The title asks each time the
// Install screen is wanted, so a request that comes sooner than RESCAN_MIN_MS after the one before waits for its turn
// instead of listing everything again at once.
static void rescan_locked(void) {
    for (int i = 0; i < g_nroots; i++) g_roots[i].dirty++;
    g_caps.checked_ms = 0;
    g_rescan_ms = now_ms();
    g_rescan_pending = 0;
}

// POST /api/installs/rescan
void smp_rescan(void) {
    pthread_mutex_lock(&g_lock);
    if (now_ms() - g_rescan_ms >= RESCAN_MIN_MS) rescan_locked();
    else g_rescan_pending = 1;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_lock);
}

// POST /api/installs/dismiss: takes an item off the Install screen, for good (until its file is replaced by another). Its
// files are not touched, ever: this only forgets the item.
int smp_dismiss(const char *path, sbuf *out) {
    pthread_mutex_lock(&g_lock);
    int idx = -1;
    for (int i = 0; i < g_nitems && idx < 0; i++)
        if (!strcmp(g_items[i].path, path)) idx = i;
    if (idx < 0) {
        pthread_mutex_unlock(&g_lock);
        sb_puts(out, "{\"ok\":false,\"error\":\"That is not on the list.\"}");
        return 404;
    }
    if (item_busy(&g_items[idx]) || g_items[idx].verifying) {
        pthread_mutex_unlock(&g_lock);
        sb_puts(out, "{\"ok\":false,\"error\":\"This is being installed. Cancel it first.\"}");
        return 409;
    }
    char root[1800];
    snprintf(root, sizeof root, "%s", g_items[idx].root);
    if (g_items[idx].cleanup != CL_DELETED) dismissed_add_locked(path); // (its files are gone after a clean-up)
    drop_item_locked(idx);
    int left = 0;
    for (int i = 0; i < g_nitems; i++)
        if (!strcmp(g_items[i].root, root) && g_items[i].cleanup != CL_DELETED) left++;
    if (!left) known_remove_locked(root);
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    known_flush();
    sb_puts(out, "{\"ok\":true}");
    return 200;
}

// ---------- following the installs ----------

static int queue_index_locked(const char *path) {
    for (int i = 0; i < g_queue.n; i++)
        if (!strcmp(g_queue.e[i].path, path)) return i;
    return -1;
}

static void finish_stopped_locked(item *it, const char *what, int cancelled) {
    it->queued_in_smp = 0;
    it->verifying = 0;
    if (cancelled || it->cancel_requested) {
        it->state = IS_READY;
        snprintf(it->note, sizeof it->note, "Cancelled.");
        it->error[0] = 0;
    } else {
        it->state = IS_FAILED;
        snprintf(it->error, sizeof it->error, "%s", what[0] ? what : "The installation did not finish.");
    }
}

// Looks at what SMP says and moves the items along. Called with fresh queue and job caches.
static void apply_smp(const curjob *others, int nothers) {
    char remove_list[32][1024];
    int nremove = 0, stopped = 0;
    int64_t now = now_ms();
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nitems; i++) {
        item *it = &g_items[i];
        if (it->kraken || it->token[0] || (it->state != IS_QUEUED && it->state != IS_INSTALLING) || it->verifying) continue;
        if (!strcmp(it->source_type, "pkg") && it->queued_in_smp) {
            int idx = queue_index_locked(it->path);
            if (idx >= 0) {
                it->q_completed_seen = g_queue.completed;
                it->q_ahead = idx;
                int head = idx == 0 && g_queue.running;
                if (head) it->was_head = 1;
                it->state = head ? IS_INSTALLING : IS_QUEUED;
                if (!it->smp_job && g_queue.running && g_cur.valid && g_cur.active) it->smp_job = g_cur.job_id;
                if (head && g_cur.valid && g_cur.active) it->done = g_cur.processed, it->total = g_cur.total;
                // The batch stopped (an error, or a cancel): the entry it stopped at stays at the head of the queue.
                if (!g_queue.running && idx == 0 && it->smp_job && g_cur.valid && g_cur.job_id == it->smp_job && !g_cur.active &&
                    (!strcmp(g_cur.state, "failed") || !strcmp(g_cur.state, "cancelled"))) {
                    int cancelled = !strcmp(g_cur.state, "cancelled");
                    char what[300];
                    snprintf(what, sizeof what, "%s", g_cur.error[0] ? g_cur.error : "ShadowMountPlus could not install it.");
                    finish_stopped_locked(it, what, cancelled);
                    if (nremove < 32) snprintf(remove_list[nremove++], 1024, "%s", it->path);
                    stopped = 1;
                }
            } else if (it->cancel_requested) {
                finish_stopped_locked(it, "", 1);
            } else if (!it->smp_job && it->state == IS_QUEUED) {
                finish_stopped_locked(it, "It is no longer in the install queue.", 0);
            } else { // it left the queue: finished, which a check of the game confirms
                // Its own completion only: the queue counted every entry ahead of it and then it. An entry that left for
                // another reason (SMP removes the dependents of a base that failed, or the user removed it there) has none.
                it->ok_evidence = g_queue.completed - it->q_completed_seen >= it->q_ahead + 1 ||
                                  (it->was_head && g_cur.valid && g_cur.job_id == it->smp_job && !strcmp(g_cur.state, "completed") &&
                                   !g_cur.result_status);
                it->verifying = 1;
                it->state = IS_INSTALLING;
                it->verify_deadline_ms = now + VERIFY_MS;
                it->next_check_ms = 0;
            }
        } else if (strcmp(it->source_type, "pkg") && it->state == IS_INSTALLING && it->smp_job) {
            const curjob *j = g_cur.valid && g_cur.job_id == it->smp_job ? &g_cur : NULL;
            for (int k = 0; !j && k < nothers; k++)
                if (others[k].valid && others[k].job_id == it->smp_job) j = &others[k];
            if (!j) {
                if (it->cancel_requested) finish_stopped_locked(it, "", 1);
                else finish_stopped_locked(it, "ShadowMountPlus no longer reports this install.", 0);
            } else if (!strcmp(j->state, "completed") && !j->result_status) {
                it->ok_evidence = 1;
                it->verifying = 1;
                it->verify_deadline_ms = now + VERIFY_MS;
                it->next_check_ms = 0;
            } else if (!strcmp(j->state, "failed") || !strcmp(j->state, "cancelled") || (!j->active && j->result_status)) {
                finish_stopped_locked(it, j->error[0] ? j->error : "The copy did not finish.", !strcmp(j->state, "cancelled"));
            } else it->done = j->processed, it->total = j->total;
        }
    }
    if (stopped) { // what was waiting behind the one that stopped is taken out of the queue and can be started again
        for (int i = 0; i < g_nitems; i++) {
            item *it = &g_items[i];
            if (it->queued_in_smp && it->state == IS_QUEUED && !it->token[0] && nremove < 32) {
                snprintf(remove_list[nremove++], 1024, "%s", it->path);
                it->queued_in_smp = 0;
                it->state = IS_READY;
                it->smp_job = 0;
                snprintf(it->note, sizeof it->note, "Not started because an earlier install did not finish.");
            }
        }
    }
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < nremove; i++) {
        sbuf req;
        sb_init(&req);
        sb_puts(&req, "{\"action\":\"remove\",\"path\":");
        sb_json_str(&req, remove_list[i]);
        sb_puts(&req, "}");
        smp_resp r;
        smp_post("packages/queue", req.data, &r);
        sb_free(&req);
        resp_free(&r);
    }
}

// Installs through the console's own installer: the install queue tells how they go.
static void apply_streams(void) {
    char held[8][33]; // an update or DLC whose game did not install: it fails here, so the queue need not keep it
    int nheld = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nitems; i++) {
        item *it = &g_items[i];
        if (!it->token[0] || (it->state != IS_INSTALLING && it->state != IS_QUEUED) || it->verifying) continue;
        int ins = 0;
        long long done = 0, total = 0;
        char err[300] = "";
        if (iq_state(it->token, &ins, &done, &total, err, sizeof err)) {
            finish_stopped_locked(it, "The install was removed.", 0);
        } else if (ins == 3 || ins == 9) {
            // The console took the whole package. What it left in its own records (installed.c) is looked at for a while,
            // with what a deletion needs to know: process_verifications decides.
            it->ok_evidence = 1;
            it->verifying = 1;
            it->verify_deadline_ms = now_ms() + verify_ms() * 4;
            it->next_check_ms = 0;
            it->done = it->total;
        } else if (ins == 4 || ins == 5 || ins == 10) {
            finish_stopped_locked(it, err[0] ? err : "The console stopped the install.", ins == 5 && it->cancel_requested);
            if (ins == 10 && nheld < 8) snprintf(held[nheld++], sizeof held[0], "%s", it->token);
        } else {
            it->state = ins == 1 || ins == 2 || ins == 8 ? IS_INSTALLING : IS_QUEUED;
            it->done = done, it->total = total;
        }
    }
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < nheld; i++) iq_remove(held[i], 0);
}

// Another install or a running one that uses files at or inside path, or that path lies in: they must stay. skip is the
// item the path belongs to (it does not count against itself), or NULL.
static int path_in_use_locked(const char *path, const item *skip) {
    for (int i = 0; i < g_nitems; i++) {
        const item *o = &g_items[i];
        if (o == skip || !(item_busy(o) || (o->verifying))) continue;
        if (inside(path, o->path) || inside(o->path, path)) return 1;
    }
    if (!caps_usable(&g_caps)) return 0; // no ShadowMountPlus, no queue of its own
    for (int i = 0; i < g_queue.n; i++)
        if (inside(path, g_queue.e[i].path) || inside(g_queue.e[i].path, path)) return 1;
    if (g_cur.valid && g_cur.active && g_cur.source[0] && (inside(path, g_cur.source) || inside(g_cur.source, path))) return 1;
    return 0;
}

// Another install or a running one that uses the same files: they must stay.
static int in_use_locked(const item *it) { return path_in_use_locked(it->path, it); }

// Only Kraken can run a game directly from a downloaded package. If its
// listener disappears, an empty SMP queue is not evidence the source is free.
static int guard_kraken(void) {
    pthread_mutex_lock(&g_lock);
    int known = g_seen_kraken;
    pthread_mutex_unlock(&g_lock);
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/krakenmount", DATA_ROOT);
    return known || access(dir, F_OK) == 0 || errno != ENOENT || km_active();
}

// After a confirmed installation: removes the item's downloaded files (and the job's archives once everything from
// them is installed and removed). Never on doubt: any refusal keeps the files and says why.
static void clean_up(const char *path) {
    item *snap = malloc(sizeof *snap);
    if (!snap) return;
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(path);
    int busy = it ? in_use_locked(it) : 1;
    if (it) *snap = *it;
    pthread_mutex_unlock(&g_lock);
    char why[240] = "";
    int removed = 0;
    if (!it) {
        free(snap);
        return;
    }
    // Without a usable ShadowMountPlus there is no queue to ask: its installs cannot exist, and an install that still
    // reads the file is an item that is busy or verifying (checked by in_use_locked above).
    pthread_mutex_lock(&g_lock);
    int has_queue = caps_usable(&g_caps);
    pthread_mutex_unlock(&g_lock);
    if (busy) snprintf(why, sizeof why, "Another install still needs these files.");
    else if (has_queue && !fetch_queue()) snprintf(why, sizeof why, "ShadowMountPlus could not be asked about its queue.");
    else {
        pthread_mutex_lock(&g_lock); // the queue as it is now
        busy = in_use_locked(snap);
        pthread_mutex_unlock(&g_lock);
        char real[PATH_MAX], again[1800];
        refusal ref;
        memset(&ref, 0, sizeof ref);
        if (busy) snprintf(why, sizeof why, "Another install still needs these files.");
        else if (locate(snap->path, real, sizeof real, again, sizeof again, &ref) || strcmp(again, snap->root)) // a new download into it?
            snprintf(why, sizeof why, "%s", ref.error[0] ? ref.error : "This download is being worked on again.");
        else if (!guard_kraken() || km_can_remove(real, why, sizeof why))
            removed = remove_download(snap->folder, snap->root, snap->path, why, sizeof why) == 0;
    }
    pthread_mutex_lock(&g_lock);
    it = find_item_locked(path);
    if (it) {
        if (removed) {
            it->cleanup = CL_DELETED;
            it->kept_reason[0] = 0;
        } else {
            it->cleanup = CL_KEPT;
            snprintf(it->kept_reason, sizeof it->kept_reason, "%s", why);
        }
        g_revision++;
    }
    // Everything the downloaded archives held is installed and removed: the archives themselves can go. Only an archive that
    // was unpacked completely: with unpacking off, or for an archive whose content was never extracted, it is the only copy.
    int all_gone = removed;
    for (int i = 0; i < g_nitems; i++)
        if (!strcmp(g_items[i].root, snap->root) && g_items[i].cleanup != CL_DELETED) all_gone = 0;
    pthread_mutex_unlock(&g_lock);
    if (all_gone) {
        int n = 0;
        dl_output *o = dl_outputs(&n);
        for (int i = 0; o && i < n; i++) {
            char w[200];
            if (o[i].is_archive && o[i].unpacked && !strcmp(o[i].root, snap->root) && o[i].ready)
                remove_download(o[i].folder, o[i].root, o[i].path, w, sizeof w);
        }
        free(o);
    }
    if (removed) roots_dirty(snap->root);
    free(snap);
}

// ---------- deleting the downloaded files the user chose ----------

// The Install and Downloads screens can delete the downloaded files of one Install item (its .pkg, folder or image), or of
// one finished download (its whole output, archives included). Games are never uninstalled: ShadowMountPlus is only asked
// questions, and the files go through the one remover (remove_download: lstat, no links, one device, inside the job's
// output, the output inside the download folder, never the download folder itself).
//
// What is deleted must be exactly what the user confirmed, and any doubt refuses. So it takes two requests:
//   preview=1       measures what a deletion would remove (the paths, the files, the bytes on disk, the downloads that go with
//                   it) and answers that with a token: a fingerprint of exactly that.
//   token=<token>   asks for the deletion. What would be removed is measured again and the token must still fit, or nothing is
//                   deleted ("changed"). The deletion is queued at once (HTTP 202) and runs on a thread of its own, which
//                   measures it a third time before it removes anything; the title reads the result from GET /api/installs
//                   ("deletes"), as it reads everything else.
// Refused, with the reason and nothing deleted: anything that is busy (downloading, unpacking, moving, or used by a queued
// or running install, above or below the files), files that have changed or cannot be looked at completely (another drive
// inside them, unreadable folders, too many entries), and a game the console may run from them (see prove_no_game).

// Is name the only thing in dir?
static int only_entry(const char *dir, const char *name) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int ok = 1, seen = 0;
    struct dirent *e;
    while (ok && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!strcmp(e->d_name, name)) seen = 1;
        else ok = 0;
    }
    closedir(d);
    return ok && seen;
}

#define SC_PATHS 4
#define SC_ITEMS 8
#define SC_NAMES 24
#define SC_GAMES 48
#define WALK_BUDGET 2000000

typedef struct {
    char path[1800], real[PATH_MAX];
    long long bytes;
    long files, folders;
} sc_target;

// What one deletion would take.
typedef struct {
    int kind;                       // 0: the files of one Install item, 1: the whole output of one download
    char key[1100];                 // kind 0: the item's path
    int job_id;                     // kind 1: the download's id
    char want[24];                  // the token the user was shown ("" for a preview)
    char name[256];
    char folder[1024], root[1800];  // the download folder; the output the files are in
    int root_is_file, root_goes;    // root_goes: the output's folder goes too (kind 0: the item is all that is in it)
    sc_target t[SC_PATHS];
    int nt;
    long long bytes;
    long files, folders;
    int unpacked;                   // it holds an unpacked game (or archives that were unpacked)
    int njobs, jobs[DEL_JOBS];     // the downloads of the Downloads list that go with it
    char job_name[SC_NAMES][160];
    int nitems, installed;          // the Install items below it, and whether one of them is installed
    char item_name[SC_ITEMS][160];
    int item_installed[SC_ITEMS];
    int ngames, games_over;         // game folders and images in it (and around it): what could run from it
    char games[SC_GAMES][1800];
    int folder_games;               // game folders (not images) inside it
    int packages;                   // Kraken can run directly from these
    int libs;                       // a folder called fakelib or fakelib2, or .prx or .sprx files, in it: what a fakelib is made of
    char token[24];
    int del_id;                     // SC_COMMIT: the record of the deletion that was queued
} scope_t;

enum { SC_PREVIEW, SC_COMMIT, SC_RECHECK };

#define CHANGED_TEXT "What would be deleted has changed since you were asked. Ask again."
#define CANT_CHECK "Debrid Manager can't check that the console doesn't run a game from these files, so they stay."

static void scope_add_target(scope_t *sc, const char *path) {
    if (sc->nt == SC_PATHS) return;
    sc_target *t = &sc->t[sc->nt++];
    memset(t, 0, sizeof *t);
    snprintf(t->path, sizeof t->path, "%s", path);
    if (!realpath(path, t->real)) snprintf(t->real, sizeof t->real, "%s", path);
}

// Do the files in scope touch p: are they p, inside it, or does p lie inside them?
static int scope_touches(const scope_t *sc, const char *p) {
    if (!p[0]) return 0;
    for (int i = 0; i < sc->nt; i++)
        if (overlaps(p, sc->t[i].path) || overlaps(p, sc->t[i].real)) return 1;
    return 0;
}

// ----- walking the files -----

typedef struct {
    scope_t *sc;
    long budget;
    long long bytes;
    long files, folders;
    dev_t dev;
    int incomplete; // something could not be looked at: another drive, an unreadable folder, too many entries
} walk_t;

static void game_found(scope_t *sc, const char *path) {
    for (int i = 0; i < sc->ngames; i++)
        if (!strcmp(sc->games[i], path)) return;
    if (sc->ngames == SC_GAMES) sc->games_over = 1;
    else snprintf(sc->games[sc->ngames++], sizeof sc->games[0], "%s", path);
}

// The files ShadowMountPlus runs a game from besides a game folder: an image.
static int is_image_name(const char *name) {
    return smp_image_name(name) ||
           !strcasecmp(name, "pfs_image.dat");
}

// The entry of dir that is called name in any case (a drive that does not tell upper from lower case finds it by any spelling,
// and ShadowMountPlus goes by the path): 1 when there is one, with its own spelling in out.
static int entry_ci(const char *dir, const char *name, char *out, size_t len) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int found = 0;
    struct dirent *e;
    while (!found && (e = readdir(d)))
        if (!strcasecmp(e->d_name, name)) {
            snprintf(out, len, "%s", e->d_name);
            found = 1;
        }
    closedir(d);
    return found;
}

// A game folder (as ShadowMountPlus tells one): sce_sys/param.json or param.sfo, in whatever case they are spelled.
static int has_game_param(const char *dir) {
    static const char *const names[] = {"param.json", "param.sfo"};
    char sys[300], sysdir[2200];
    if (!entry_ci(dir, "sce_sys", sys, sizeof sys)) return 0;
    snprintf(sysdir, sizeof sysdir, "%s/%s", dir, sys);
    for (int i = 0; i < 2; i++) {
        char file[300], p[2600];
        struct stat st;
        if (!entry_ci(sysdir, names[i], file, sizeof file)) continue;
        snprintf(p, sizeof p, "%s/%s", sysdir, file);
        if (!stat(p, &st) && S_ISREG(st.st_mode)) return 1;
    }
    return 0;
}

static int is_fakelib_name(const char *name) { return !strcasecmp(name, "fakelib") || !strcasecmp(name, "fakelib2"); }

// A backport folder: ShadowMountPlus lays one over a game's files (it reports its backport_path), and keeps them in a folder
// called backports of a scan folder, one folder to a title, or has fakelib in them.
static int in_backports(const char *dir) {
    char parent[2200];
    dir_name(dir, parent, sizeof parent);
    return strcmp(parent, dir) && !strcasecmp(base_name(parent), "backports");
}

static int has_fakelib(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    int found = 0;
    struct dirent *e;
    while (!found && (e = readdir(d))) found = is_fakelib_name(e->d_name);
    closedir(d);
    return found;
}

// Could the console run something from this folder? A game folder or a backport folder.
static int holds_game(const char *dir) { return has_game_param(dir) || in_backports(dir) || has_fakelib(dir); }

// Adds up what is at path (links are counted, never followed) and notes the game folders and images in it.
static void walk(const char *path, int depth, walk_t *w) {
    struct stat st;
    if (lstat(path, &st)) {
        if (errno != ENOENT) w->incomplete = 1;
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        w->files++;
        if (S_ISREG(st.st_mode)) {
            w->bytes += st.st_size;
            if (is_image_name(base_name(path))) game_found(w->sc, path);
            if (ends_with(path, ".pkg")) w->sc->packages = 1;
            if (ends_with(path, ".prx") || ends_with(path, ".sprx")) w->sc->libs = 1;
        }
        return;
    }
    if (is_fakelib_name(base_name(path))) w->sc->libs = 1;
    if (depth > 40 || st.st_dev != w->dev) {
        w->incomplete = 1;
        return;
    }
    DIR *d = opendir(path);
    if (!d) {
        w->incomplete = 1;
        return;
    }
    w->folders++;
    int sce_sys = 0, fakelib = 0;
    struct dirent *e;
    while (!w->incomplete && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (--w->budget < 0) {
            w->incomplete = 1;
            break;
        }
        if (!strcasecmp(e->d_name, "sce_sys")) sce_sys = 1;
        if (is_fakelib_name(e->d_name)) fakelib = 1;
        char child[2100];
        snprintf(child, sizeof child, "%s/%s", path, e->d_name);
        walk(child, depth + 1, w);
    }
    closedir(d);
    if (w->incomplete) return;
    if (sce_sys && has_game_param(path)) {
        game_found(w->sc, path);
        w->sc->folder_games++;
    } else if (fakelib || in_backports(path)) {
        game_found(w->sc, path);
    }
}

// ----- the games the console may run from the files -----

// ShadowMountPlus's scan folders (the console's own records of where games are come from its settings file; without custom
// folders it looks in its built-in ones) and how deep it looks into each.
typedef struct {
    char root[64][1100];
    int n, depth, custom;
    char fakelib[1100]; // the folder it lays over backported games (the global fakelib): it is something the console runs from
} scan_cfg;

static const char *smp_dir(void) {
    static char dir[700];
    snprintf(dir, sizeof dir, "%s/shadowmount", DATA_ROOT);
    return dir;
}

static int scan_add(scan_cfg *c, const char *path) {
    if (path[0] != '/' || strlen(path) >= sizeof c->root[0] || c->n == 64) return -1;
    snprintf(c->root[c->n], sizeof c->root[0], "%s", path);
    strip_slash(c->root[c->n]);
    c->n++;
    return 0;
}

// 0 when its folders are known, -1 when its settings file could not be read completely.
static int scan_load(scan_cfg *c) {
    memset(c, 0, sizeof *c);
    c->depth = 1;
    snprintf(c->fakelib, sizeof c->fakelib, "%s/fakelib", smp_dir());
    char file[800];
    snprintf(file, sizeof file, "%s/config.ini", smp_dir());
    FILE *f = fopen(file, "r");
    if (!f && errno != ENOENT) return -1;
    char line[1300], section[40] = "";
    int bad = 0, rec = 0;
    while (f && fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        if (n && line[n - 1] != '\n' && !feof(f)) {
            bad = 1; // a line longer than it can be read
            break;
        }
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#' || *p == ';') continue;
        if (*p == '[') {
            char *q = strchr(p, ']');
            snprintf(section, sizeof section, "%.*s", q ? (int)(q - p - 1) : 0, p + 1);
            continue;
        }
        char *eq = strchr(p, '=');
        if (!eq) continue;
        char *key = p, *val = eq + 1;
        while (eq > key && (eq[-1] == ' ' || eq[-1] == '\t')) eq--;
        *eq = 0;
        while (*val == ' ' || *val == '\t') val++;
        int in_scan = !strcasecmp(section, "scan");
        if ((in_scan && !strcasecmp(key, "path")) || !strcasecmp(key, "scanpath")) {
            if (scan_add(c, val)) bad = 1;
            c->custom = 1;
        } else if (!strcasecmp(key, "recursive_scan")) { // the old way to say depth 2 (ShadowMountPlus converts it when it starts)
            if (!strcasecmp(val, "on") || !strcasecmp(val, "true") || !strcasecmp(val, "yes") || !strcasecmp(val, "ro") || !strcmp(val, "1")) rec = 1;
            else if (strcasecmp(val, "off") && strcasecmp(val, "false") && strcasecmp(val, "no") && strcasecmp(val, "rw") && strcmp(val, "0")) bad = 1;
        } else if ((!strcasecmp(section, "fakelib") && !strcasecmp(key, "global_path")) || !strcasecmp(key, "global_fakelib_path")) {
            // read-only: where it takes the fakelib files it lays over every backported game
            if (val[0] != '/' || strlen(val) >= sizeof c->fakelib) bad = 1;
            else {
                snprintf(c->fakelib, sizeof c->fakelib, "%s", val);
                strip_slash(c->fakelib);
            }
        } else if ((in_scan && !strcasecmp(key, "depth")) || !strcasecmp(key, "scan_depth")) {
            int v = atoi(val);
            c->depth = v < 1 ? 1 : v > 2 ? 2 : v;
            if (!isdigit((unsigned char)*val)) c->depth = 2; // not a number: look as deep as it ever does
        }
    }
    if (f) fclose(f);
    if (bad) return -1;
    if (rec) c->depth = 2;
    if (!c->custom) {
        char p[1100];
        snprintf(p, sizeof p, "%s/homebrew", DATA_ROOT), scan_add(c, p);
        snprintf(p, sizeof p, "%s/etaHEN/games", DATA_ROOT), scan_add(c, p);
        for (int i = 0; i < 10; i++) {
            const char *kind = i < 8 ? "usb" : "ext";
            int n = i < 8 ? i : i - 8;
            snprintf(p, sizeof p, "%s/%s%d", MNT_ROOT, kind, n), scan_add(c, p);
            snprintf(p, sizeof p, "%s/%s%d/homebrew", MNT_ROOT, kind, n), scan_add(c, p);
            snprintf(p, sizeof p, "%s/%s%d/etaHEN/games", MNT_ROOT, kind, n), scan_add(c, p);
        }
    }
    return 0;
}

// How many parts below root is path: 0 for root itself, -1 when it is not inside it.
static int parts_below(const char *root, const char *path) {
    if (!inside(root, path)) return -1;
    size_t n = strlen(root);
    const char *s = path + n;
    int parts = 0;
    while (*s) {
        while (*s == '/') s++;
        if (!*s) break;
        parts++;
        while (*s && *s != '/') s++;
    }
    return parts;
}

// Does a list ShadowMountPlus gave show something at or around the files? array: the list in the answer; field: the path in
// each entry (NULL when the entries are the paths); field2: another path an entry may hold (or NULL).
static int listed_around(const scope_t *sc, const char *body, const char *array, const char *field, const char *field2) {
    for (const char *e = json_array_first(json_find(body, array)); e; e = json_array_next(e)) {
        char p[1800];
        for (int k = 0; k < 2; k++) {
            const char *f = k ? field2 : field;
            p[0] = 0;
            if (!field) {
                if (k) break;
                json_string(e, p, sizeof p);
            } else if (f) jstr(e, f, p, sizeof p);
            strip_slash(p);
            if (p[0] && scope_touches(sc, p)) return 1;
        }
    }
    return 0;
}

// Asks one of its lists. 0 when it answered with the list (the answer is in r), else -1 and *old says it does not know the call.
static int smp_list_call(const char *endpoint, const char *req, const char *array, smp_resp *r, int *old) {
    smp_post(endpoint, req, r);
    *old = r->http == 404;
    const char *v = r->ok && r->body.data ? json_find(r->body.data, array) : NULL;
    return v && *v == '[' ? 0 : -1; // a list, not something else under its name (that would look like an empty one)
}

// Is there a game ShadowMountPlus runs, or will run, from the files? Only a game folder (sce_sys/param.json or param.sfo) or
// an image can be one, and sc lists those in the files and around them. 0 when none is there, or when it is shown that none of
// them is a game ShadowMountPlus has registered (its games, its images and its manual list all say so, and none lies in a
// folder it scans); 1 when one is (r says which); -1 when that could not be told: ShadowMountPlus is not running, does not
// report its games, or did not answer (an unknown route, an error, a title it has not scanned yet cannot be told apart from
// one that is not there, so any of them refuses).
static int prove_no_game(const scope_t *sc, refusal *r) {
    if (sc->games_over) {
        refuse(r, 409, "unchecked", "There are too many games in these files to check them all, so nothing was deleted.");
        return -1;
    }
    // The folder it lays over backported games (its global fakelib) is something the console runs from, though no list names it: it
    // stays when the files hold it or sit inside it. (A game in the files is what needs it to answer; this only reads its settings.
    // An unreadable file is a doubt when there is a game to be sure about, or when the files hold what a fakelib is made of: a folder
    // called fakelib or fakelib2, or .prx or .sprx files. Packages and archives without either stay deletable.)
    {
        scan_cfg *fc = malloc(sizeof *fc);
        int touched = 0, unread = !fc || scan_load(fc);
        if (!unread && fc->fakelib[0]) {
            char rr[PATH_MAX];
            touched = scope_touches(sc, fc->fakelib) || (realpath(fc->fakelib, rr) && scope_touches(sc, rr));
        }
        free(fc);
        if (touched) {
            refuse(r, 409, "in_place", "ShadowMountPlus uses a folder in these files for its fakelib files, so they stay.");
            return 1;
        }
        if (unread && sc->libs) {
            refuse(r, 409, "unchecked", CANT_CHECK " Its settings could not be read.");
            return -1;
        }
    }
    if ((sc->packages || sc->ngames) && guard_kraken()) {
        for (int i = 0; i < sc->nt; i++) {
            char why[240];
            if (!km_can_remove(sc->t[i].real, why, sizeof why)) {
                refuse(r, 409, "unchecked", "%s", why);
                return -1;
            }
        }
        if (km_active()) return 0;
    }
    if (!sc->ngames) return 0; // nothing a game can run from
    caps_t caps = read_caps();
    if (!caps.ok) {
        refuse(r, 409, "unchecked", CANT_CHECK " Try again once ShadowMountPlus is running.");
        return -1;
    }
    if (!caps.list_games || !caps.list_images || !caps.list_manual) {
        refuse(r, 409, "unchecked", CANT_CHECK " This ShadowMountPlus does not report its games. Update ShadowMountPlus and try again.");
        return -1;
    }
    static const struct {
        const char *endpoint, *req, *array, *field, *field2;
    } ask[3] = {{"games", "{\"include_size\":false}", "games", "path", "backport_path"},
                {"images", "{}", "images", "path", NULL},
                {"manual/list", "{}", "paths", NULL, NULL}};
    int rc = 0;
    for (int i = 0; i < 3 && !rc; i++) {
        smp_resp resp;
        int old = 0;
        if (smp_list_call(ask[i].endpoint, ask[i].req, ask[i].array, &resp, &old)) {
            refuse(r, 409, "unchecked", old ? CANT_CHECK " This ShadowMountPlus does not report its games. Update ShadowMountPlus and try again."
                                            : CANT_CHECK " ShadowMountPlus did not give its list of games. Try again in a moment.");
            rc = -1;
        } else if (listed_around(sc, resp.body.data, ask[i].array, ask[i].field, ask[i].field2)) {
            refuse(r, 409, "in_place", "The console runs this game from these files, so they stay.");
            rc = 1;
        }
        resp_free(&resp);
    }
    if (rc) return rc;
    // Its manual list on disk (what it reads when it starts), and its scan folders: a game in one of those is registered or
    // about to be, whether it has found it yet or not.
    char file[800];
    snprintf(file, sizeof file, "%s/manual.lst", smp_dir());
    FILE *f = fopen(file, "r");
    if (!f && errno != ENOENT) {
        refuse(r, 409, "unchecked", CANT_CHECK " Its list of games could not be read.");
        return -1;
    }
    char line[1900];
    while (f && !rc && fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
        char *path = line;
        while (*path == ' ' || *path == '\t') path++; // ShadowMountPlus trims a line
        if (path[0] != '/') continue;
        strip_slash(path);
        if (scope_touches(sc, path)) {
            refuse(r, 409, "in_place", "The console runs this game from these files, so they stay.");
            rc = 1;
        }
    }
    if (f) fclose(f);
    if (rc) return rc;
    scan_cfg *cfg = malloc(sizeof *cfg);
    if (!cfg || scan_load(cfg)) {
        free(cfg);
        refuse(r, 409, "unchecked", CANT_CHECK " Its settings could not be read.");
        return -1;
    }
    for (int g = 0; g < sc->ngames && !rc; g++)
        for (int k = 0; k < cfg->n && !rc; k++) {
            char rr[PATH_MAX];
            int d = parts_below(cfg->root[k], sc->games[g]);
            if (d < 0 && realpath(cfg->root[k], rr)) d = parts_below(rr, sc->games[g]);
            if (d >= 0 && d <= cfg->depth) {
                refuse(r, 409, "in_place", "ShadowMountPlus scans this folder for games, so it runs a game from these files. They stay.");
                rc = 1;
            }
        }
    free(cfg);
    return rc;
}

// ----- what a deletion would take -----

// The question of locate() for a deletion: its "not ready to install" is "not finished" here.
static int locate_for_delete(const char *path, char *real, size_t rl, char *root, size_t rootl, refusal *r) {
    if (!locate(path, real, rl, root, rootl, r)) return 0;
    if (!strcmp(r->code, "busy")) {
        char why[300];
        snprintf(why, sizeof why, "%s", r->error);
        const char *rest = strstr(why, "install. ");
        snprintf(r->error, sizeof r->error, "This download is not finished. %s", rest ? rest + 9 : "");
    }
    return -1;
}

// One Install item: its own .pkg, folder or image, and nothing else of its download.
static int scope_front_item(scope_t *sc, int mode, refusal *r) {
    item *snap = malloc(sizeof *snap);
    if (!snap) {
        refuse(r, 500, "memory", "Out of memory.");
        return -1;
    }
    char real[PATH_MAX], root[1800];
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(sc->key);
    int found = it != NULL;
    if (found) *snap = *it;
    pthread_mutex_unlock(&g_lock);
    int rc = -1;
    if (!found) refuse(r, 404, "not_listed", "That is not on the list.");
    else if (item_busy(snap) || snap->verifying) refuse(r, 409, "busy", "This is being installed. Cancel it first.");
    else if (snap->deleting && mode != SC_RECHECK) refuse(r, 409, "busy", "These files are already being deleted.");
    else if (snap->cleanup == CL_DELETED) refuse(r, 409, "removed", "The files were already deleted after the install.");
    else if (locate_for_delete(sc->key, real, sizeof real, root, sizeof root, r)) {}
    else if (strcmp(root, snap->root)) refuse(r, 409, "busy", "This download is being worked on again.");
    else rc = 0;
    if (!rc) {
        snprintf(sc->name, sizeof sc->name, "%s", snap->title_name[0] ? snap->title_name : snap->name);
        snprintf(sc->folder, sizeof sc->folder, "%s", snap->folder);
        snprintf(sc->root, sizeof sc->root, "%s", snap->root);
        sc->root_is_file = snap->root_is_file;
        char parent[1800];
        dir_name(snap->path, parent, sizeof parent);
        sc->root_goes = !snap->root_is_file && strcmp(snap->path, snap->root) && !strcmp(parent, snap->root) &&
                        only_entry(snap->root, base_name(snap->path));
        scope_add_target(sc, sc->root_goes ? snap->root : snap->path);
    }
    free(snap);
    return rc;
}

// One finished (or failed, paused or cancelled) download: its whole output, the archives with it. A job whose output is one
// file also has its half-written .part files.
static int scope_front_job(scope_t *sc, refusal *r) {
    int n = 0, at = -1, rc = -1;
    dl_output *o = dl_outputs(&n);
    for (int i = 0; o && i < n; i++)
        if (o[i].id == sc->job_id) at = i;
    if (at < 0) refuse(r, 404, "not_listed", "That download is not on the list.");
    else if (o[at].active) refuse(r, 409, "busy", "%s Cancel it first, or wait until it has finished.", o[at].busy[0] ? o[at].busy : "It is still working.");
    else {
        snprintf(sc->name, sizeof sc->name, "%s", base_name(o[at].path));
        snprintf(sc->folder, sizeof sc->folder, "%s", o[at].folder);
        snprintf(sc->root, sizeof sc->root, "%s", o[at].root);
        sc->root_is_file = o[at].root_is_file;
        // What is there: the output (a folder, or the file), and for a file its half-written .part files. A paused download may
        // have only those.
        static const char *const suffix[] = {"", ".part", ".part.state"};
        for (int s = 0; s < (sc->root_is_file ? 3 : 1); s++) {
            char p[1900];
            struct stat st;
            snprintf(p, sizeof p, "%s%s", sc->root, suffix[s]);
            if (!lstat(p, &st)) scope_add_target(sc, p);
        }
        if (sc->nt) rc = 0;
        else refuse(r, 404, "missing", "The files are no longer there.");
    }
    free(o);
    return rc;
}

static void fnv(uint64_t *h, const void *p, size_t n) {
    const unsigned char *c = p;
    for (size_t i = 0; i < n; i++) *h = (*h ^ c[i]) * 1099511628211ull;
}

static void scope_token(scope_t *sc) {
    uint64_t h = 14695981039346656037ull;
    fnv(&h, &sc->kind, sizeof sc->kind);
    fnv(&h, sc->kind ? (const void *)&sc->job_id : (const void *)sc->key, sc->kind ? sizeof sc->job_id : strlen(sc->key));
    fnv(&h, &sc->root_goes, sizeof sc->root_goes);
    for (int i = 0; i < sc->nt; i++) {
        fnv(&h, sc->t[i].real, strlen(sc->t[i].real) + 1);
        fnv(&h, &sc->t[i].bytes, sizeof sc->t[i].bytes);
        fnv(&h, &sc->t[i].files, sizeof sc->t[i].files);
        fnv(&h, &sc->t[i].folders, sizeof sc->t[i].folders);
    }
    for (int i = 0; i < sc->njobs; i++) fnv(&h, &sc->jobs[i], sizeof sc->jobs[i]);
    snprintf(sc->token, sizeof sc->token, "%016llx", (unsigned long long)h);
}

// The deleting mark of every item follows the deletions that are queued or running: set for the files inside them and around them,
// and gone with the deletion. Called whenever one is queued, taken back or ends.
static void items_deleting_locked(void) {
    for (int i = 0; i < g_nitems; i++) g_items[i].deleting = del_overlaps_locked(g_items[i].path);
}

// 1 when a token is the shape of one this service gave: sixteen hexadecimal digits.
static int token_shaped(const char *t) {
    if (strlen(t) != 16) return 0;
    for (; *t; t++)
        if (!isxdigit((unsigned char)*t)) return 0;
    return 1;
}

// What works on files at or around these, as far as this service knows without asking anyone: downloads, unpacking and moving
// (the Downloads list), installs (above or below), another deletion. Also fills in the downloads that go with the files and the
// items in them. 0 when nothing does; else -1 and r says what.
static int scope_busy(scope_t *sc, int mode, refusal *r) {
    sc->njobs = sc->nitems = 0;
    int n = 0, rc = 0;
    dl_output *o = dl_outputs(&n);
    for (int k = 0; o && k < n && !rc; k++) {
        int mine = sc->kind && (o[k].id == sc->job_id || inside(sc->root, o[k].path));
        if (o[k].active && (scope_touches(sc, o[k].root) || scope_touches(sc, o[k].path))) {
            refuse(r, 409, "busy", "Another download into the same folder is still working.");
            rc = -1;
        } else if (!mine && o[k].resumable && scope_touches(sc, o[k].path)) {
            // paused or failed: its half-written file is in the files, and resuming it would put it back
            refuse(r, 409, "busy", "A download that is paused or failed keeps its files here (%s). Cancel it first, or let it finish.",
                   o[k].name[0] ? o[k].name : base_name(o[k].path));
            rc = -1;
        } else if (mine) {
            if (sc->njobs == DEL_JOBS) {
                refuse(r, 409, "unchecked", "Too many downloads share these files to list them all, so nothing was deleted.");
                rc = -1;
                break;
            }
            if (sc->njobs < SC_NAMES) snprintf(sc->job_name[sc->njobs], sizeof sc->job_name[0], "%s", base_name(o[k].path));
            sc->jobs[sc->njobs++] = o[k].id;
            sc->unpacked |= o[k].unpacked;
        }
    }
    free(o);
    if (rc) return -1;

    pthread_mutex_lock(&g_lock);
    const item *self = sc->kind ? NULL : find_item_locked(sc->key);
    for (int i = 0; i < g_ndels && !rc && mode != SC_RECHECK; i++) // (the deletion's own look is of its own, running, entry)
        if ((g_dels[i].state == DS_QUEUED || g_dels[i].state == DS_RUNNING) && (scope_touches(sc, g_dels[i].path) || scope_touches(sc, g_dels[i].real))) {
            refuse(r, 409, "busy", "These files are already being deleted.");
            rc = -1;
        }
    for (int i = 0; i < g_nitems && !rc; i++) {
        const item *it = &g_items[i];
        if (!scope_touches(sc, it->path)) continue;
        int within = inside(sc->t[0].path, it->path) || inside(sc->t[0].real, it->path); // an item around the files may be marked for another deletion
        if (it != self && (item_busy(it) || it->verifying || (it->deleting && within && mode != SC_RECHECK))) {
            refuse(r, 409, "busy", "Another install still needs these files.");
            rc = -1;
        } else if (within) {
            if (sc->nitems < SC_ITEMS) {
                snprintf(sc->item_name[sc->nitems], sizeof sc->item_name[0], "%s", it->title_name[0] ? it->title_name : it->name);
                sc->item_installed[sc->nitems] = it->installed || it->base_installed;
                sc->nitems++;
            }
            sc->installed |= it->installed || it->base_installed;
        }
    }
    for (int i = 0; i < sc->nt && !rc; i++)
        if (path_in_use_locked(sc->t[i].path, self) || path_in_use_locked(sc->t[i].real, self)) {
            refuse(r, 409, "busy", "Another install still needs these files.");
            rc = -1;
        }
    pthread_mutex_unlock(&g_lock);
    return rc ? -1 : 0;
}

// What ShadowMountPlus has queued and is doing now (its queue and its current storage job). Asks it, so it takes a moment.
static int scope_smp_busy(scope_t *sc, refusal *r) {
    caps_t caps;
    caps_copy(&caps);
    if (!caps_usable(&caps)) return 0;
    curjob cur;
    if (!fetch_queue()) {
        refuse(r, 409, "unchecked", "ShadowMountPlus could not be asked about its queue, so nothing was deleted.");
        return -1;
    }
    int rc = 0;
    pthread_mutex_lock(&g_lock);
    const item *self = sc->kind ? NULL : find_item_locked(sc->key);
    for (int i = 0; i < sc->nt && !rc; i++)
        if (path_in_use_locked(sc->t[i].path, self) || path_in_use_locked(sc->t[i].real, self)) rc = -1;
    pthread_mutex_unlock(&g_lock);
    if (rc) refuse(r, 409, "busy", "Another install still needs these files.");
    else if (fetch_job(0, &cur) && cur.active && (scope_touches(sc, cur.source) || scope_touches(sc, cur.destination))) {
        refuse(r, 409, "busy", "ShadowMountPlus is working on these files.");
        rc = -1;
    }
    return rc;
}

// Measures the files: how many, how big, and which game folders and images are in them and around them. Starts from nothing, so
// it can be done again.
static int scope_measure(scope_t *sc, refusal *r) {
    sc->bytes = 0;
    sc->files = sc->folders = 0;
    sc->ngames = sc->games_over = sc->folder_games = sc->libs = sc->packages = 0;
    for (int i = 0; i < sc->nt; i++) {
        struct stat st;
        walk_t w;
        memset(&w, 0, sizeof w);
        w.sc = sc;
        w.budget = WALK_BUDGET;
        sc->t[i].bytes = 0;
        sc->t[i].files = sc->t[i].folders = 0;
        if (lstat(sc->t[i].real, &st)) {
            if (!i) {
                refuse(r, 404, "missing", "The files are no longer there.");
                return -1;
            }
            continue;
        }
        w.dev = st.st_dev;
        walk(sc->t[i].real, 0, &w);
        if (w.incomplete) {
            refuse(r, 409, "unchecked", "These files could not all be looked at, so nothing was deleted.");
            return -1;
        }
        sc->t[i].bytes = w.bytes;
        sc->t[i].files = w.files;
        sc->t[i].folders = w.folders;
        sc->bytes += w.bytes;
        sc->files += w.files;
        sc->folders += w.folders;
    }
    if (sc->folder_games) sc->unpacked = 1;
    char rf[PATH_MAX], up[PATH_MAX];
    if (!realpath(sc->folder, rf)) snprintf(rf, sizeof rf, "%s", sc->folder);
    snprintf(up, sizeof up, "%s", sc->t[0].real);
    while (strcmp(up, "/") && inside(rf, up) && strcmp(up, rf)) { // each folder from the files up to the download folder
        char parent[PATH_MAX];
        dir_name(up, parent, sizeof parent);
        if (!strcmp(parent, up)) break;
        snprintf(up, sizeof up, "%s", parent);
        if (inside(rf, up) && holds_game(up)) game_found(sc, up);
    }
    return 0;
}

// Takes the deletion back (its note, its marks, its place in the list) when it cannot go on after it was queued.
static void scope_unqueue(scope_t *sc) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ndels; i++)
        if (g_dels[i].id == sc->del_id) {
            const del_t *d = &g_dels[i];
            pend_undo_locked(d->path);
            if (strcmp(d->path, d->real)) pend_undo_locked(d->real);
            memmove(&g_dels[i], &g_dels[i + 1], (size_t)(g_ndels - i - 1) * sizeof g_dels[0]);
            g_ndels--;
            break;
        }
    items_deleting_locked();
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    known_flush();
}

// The confirming request: nothing is busy with the files, so the deletion is written down, the files are marked and it is queued.
// It does not measure, and it does not ask ShadowMountPlus: the deletion does both just before it removes anything, and what it
// finds there (against the token the user was shown) is what counts.
static int scope_queue(scope_t *sc, refusal *r) {
    pthread_mutex_lock(&g_lock);
    const item *self = sc->kind ? NULL : find_item_locked(sc->key);
    int rc = 0;
    for (int i = 0; i < g_ndels && !rc; i++)
        if ((g_dels[i].state == DS_QUEUED || g_dels[i].state == DS_RUNNING) &&
            (scope_touches(sc, g_dels[i].path) || scope_touches(sc, g_dels[i].real)))
            rc = -2;
    for (int i = 0; i < g_nitems && !rc; i++) {
        const item *it = &g_items[i];
        if (it == self || !scope_touches(sc, it->path)) continue;
        int within = inside(sc->t[0].path, it->path) || inside(sc->t[0].real, it->path);
        if (item_busy(it) || it->verifying || (it->deleting && within)) rc = -1;
    }
    if (!rc && !sc->kind && (!self || item_busy(self) || self->verifying || self->deleting)) rc = -1;
    for (int i = 0; i < sc->nt && !rc; i++)
        if (path_in_use_locked(sc->t[i].path, self) || path_in_use_locked(sc->t[i].real, self)) rc = -1;
    if (!rc && g_ndels == MAX_DELS) { // a place in the list of deletions: the oldest finished one goes when it is full
        int old = -1;
        for (int i = 0; i < g_ndels; i++)
            if (g_dels[i].state >= DS_DONE) {
                old = i;
                break;
            }
        if (old < 0) rc = -3;
        else memmove(&g_dels[old], &g_dels[old + 1], (size_t)(--g_ndels - old) * sizeof g_dels[0]);
    }
    if (!rc) { // written down before anything is removed (see g_pend)
        int a = pend_add_locked(sc->t[0].path);
        int b = strcmp(sc->t[0].path, sc->t[0].real) ? pend_add_locked(sc->t[0].real) : 0;
        if (a < 0 || b < 0) {
            if (a >= 0) pend_undo_locked(sc->t[0].path);
            if (b >= 0) pend_undo_locked(sc->t[0].real);
            rc = -4;
        }
    }
    if (!rc) {
        del_t *d = &g_dels[g_ndels++];
        memset(d, 0, sizeof *d);
        d->id = ++g_del_seq;
        d->state = DS_QUEUED; // it counts as being deleted from now on, but no thread takes it until the rest of this has gone well (armed)
        d->kind = sc->kind;
        d->job_id = sc->job_id;
        d->njobs = sc->njobs;
        memcpy(d->jobs, sc->jobs, sizeof(int) * (size_t)sc->njobs);
        snprintf(d->name, sizeof d->name, "%s", sc->name);
        snprintf(d->key, sizeof d->key, "%s", sc->key);
        snprintf(d->path, sizeof d->path, "%s", sc->t[0].path);
        snprintf(d->real, sizeof d->real, "%s", sc->t[0].real);
        snprintf(d->token, sizeof d->token, "%s", sc->want);
        sc->del_id = d->id;
        items_deleting_locked();
        g_revision++;
    }
    pthread_mutex_unlock(&g_lock);
    if (rc == -2) refuse(r, 409, "busy", "These files are already being deleted.");
    else if (rc == -3) refuse(r, 409, "busy", "Too many deletions are waiting. Try again when some have finished.");
    else if (rc == -4) refuse(r, 409, "busy", "Too many deletions have not ended cleanly. Delete the downloaded files that are left first.");
    else if (rc) refuse(r, 409, "busy", "Another install still needs these files.");
    if (rc) return -1;
    if (known_flush()) { // without the note a restart in the middle of it would leave no trace
        scope_unqueue(sc);
        refuse(r, 500, "record", "Debrid Manager could not write down that it was going to delete these files, so nothing was deleted.");
        return -1;
    }
    // From now on a new download into these files is refused (smp_path_deleting). One that was made before it was refused is
    // looked for now, so it does not get its files deleted under it.
    int n = 0;
    dl_output *o = dl_outputs(&n);
    int late = 0;
    for (int k = 0; o && k < n && !late; k++)
        late = o[k].active && (scope_touches(sc, o[k].root) || scope_touches(sc, o[k].path));
    free(o);
    if (late) {
        scope_unqueue(sc);
        refuse(r, 409, "busy", "Another download into the same folder is still working.");
        return -1;
    }
    pthread_mutex_lock(&g_lock); // queued for good: the delete thread may take it now
    for (int i = 0; i < g_ndels; i++)
        if (g_dels[i].id == sc->del_id) g_dels[i].armed = 1;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

// Measures what a deletion of sc->kind/key/job_id would take, and checks that it may. 0 when it may (sc says what it takes and
// has the token); -1 when not (r says why). SC_COMMIT is the confirming request: it only checks that nothing is busy with the
// files, writes the deletion down, marks the files and queues it (sc->del_id). SC_RECHECK is the deletion's own last look: the
// files are marked already, and it measures them once more after everything else it asked, just before it removes them.
static int scope_build(scope_t *sc, int mode, refusal *r) {
    if (mode == SC_COMMIT && !token_shaped(sc->want)) {
        refuse(r, 409, "changed", CHANGED_TEXT);
        return -1;
    }
    if (sc->kind ? scope_front_job(sc, r) : scope_front_item(sc, mode, r)) return -1;
    if (!sc->nt) {
        refuse(r, 404, "missing", "The files are no longer there.");
        return -1;
    }
    if (scope_busy(sc, mode, r)) return -1;
    if (mode == SC_COMMIT) return scope_queue(sc, r);
    if (scope_smp_busy(sc, r) || scope_measure(sc, r) || prove_no_game(sc, r)) return -1;
    if (mode == SC_RECHECK) {
        // The last look, after the questions to ShadowMountPlus: what is measured now is what goes. The games must be the ones it
        // was asked about.
        char (*asked)[1800] = malloc(sizeof sc->games);
        if (!asked) {
            refuse(r, 500, "memory", "Out of memory.");
            return -1;
        }
        int nasked = sc->ngames, packages = sc->packages;
        memcpy(asked, sc->games, sizeof sc->games);
        int bad = scope_measure(sc, r);
        for (int i = 0; !bad && i < sc->ngames; i++) {
            int known = 0;
            for (int k = 0; k < nasked && !known; k++) known = !strcmp(asked[k], sc->games[i]);
            if (!known) bad = 1, refuse(r, 409, "changed", CHANGED_TEXT);
        }
        if (!bad && (sc->ngames != nasked || sc->packages != packages)) bad = 1, refuse(r, 409, "changed", CHANGED_TEXT);
        free(asked);
        if (bad || scope_busy(sc, mode, r)) return -1;
    }
    scope_token(sc);
    return 0;
}

// ----- deleting -----

// Removes what sc says, as the user was told. 0 when it is all gone. *freed: the bytes that went. *touched: something went, or part
// of something did.
static int remove_scope(scope_t *sc, long long *freed, int *touched, refusal *r) {
    int removed = 0, failed = 0;
    char why[240] = "";
    char gone[SC_PATHS][1800], partly[SC_PATHS][1800];
    int ngone = 0, npartly = 0;
    for (int i = 0; i < sc->nt; i++) {
        char w[240] = "";
        const char *p = sc->t[i].path;
        int rc = sc->kind || sc->root_goes ? remove_download(sc->folder, p, p, w, sizeof w) : remove_download(sc->folder, sc->root, p, w, sizeof w);
        if (!rc) {
            removed = 1;
            *freed += sc->t[i].bytes;
            snprintf(gone[ngone++], sizeof gone[0], "%s", p);
        } else {
            failed = 1;
            if (!why[0]) snprintf(why, sizeof why, "%s", w);
            long long left = measure(p); // a part may have gone before it stopped
            if (left >= 0 && left < sc->t[i].bytes) {
                *freed += sc->t[i].bytes - left;
                removed = 1;
                snprintf(partly[npartly++], sizeof partly[0], "%s", p);
            }
        }
    }
    pthread_mutex_lock(&g_lock);
    if (removed) {
        for (int g = 0; g < ngone; g++) {
            for (int i = g_nitems - 1; i >= 0; i--)
                if (inside(gone[g], g_items[i].path) && !item_busy(&g_items[i])) drop_item_locked(i);
            for (int k = g_nknown - 1; k >= 0; k--)
                if (inside(gone[g], g_known[k].root)) known_remove_locked(g_known[k].root);
        }
        if (!sc->kind && !failed) { // the item's output stays on the Install screen while something else of it is left
            int left = 0;
            for (int i = 0; i < g_nitems; i++)
                if (!strcmp(g_items[i].root, sc->root) && g_items[i].cleanup != CL_DELETED) left++;
            if (!left) known_remove_locked(sc->root);
        }
    }
    if (failed) {
        // What was only partly deleted is not what it was: it must not be installed from, so it fails with the reason (deleting it again is
        // still possible)
        for (int g = 0; g < npartly; g++)
            for (int i = 0; i < g_nitems; i++)
                if (inside(partly[g], g_items[i].path)) item_partial_locked(&g_items[i]);
        if (removed) { // and what is left of it says so too, so that listing it again does not make it whole
            pend_ended_locked(sc->t[0].path);
            if (strcmp(sc->t[0].path, sc->t[0].real)) pend_ended_locked(sc->t[0].real);
        }
    }
    *touched = removed;
    roots_dirty_locked(sc->root);
    g_revision++;
    pthread_mutex_unlock(&g_lock);
    known_flush();
    if (failed) {
        refuse(r, 409, "kept", "%s", why[0] ? why : "The files could not be removed.");
        if (removed) plat_log("installs: the files of %s could only be deleted in part (%s)", sc->name, why);
    }
    return failed ? -1 : 0;
}

static void del_record(int id, int state, long long freed, int removed_jobs, const refusal *r) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ndels; i++)
        if (g_dels[i].id == id) {
            del_t *d = &g_dels[i];
            d->state = state;
            d->freed = freed;
            d->removed_jobs = removed_jobs;
            d->done_ms = now_ms();
            if (r) {
                snprintf(d->error, sizeof d->error, "%s", r->error);
                snprintf(d->code, sizeof d->code, "%s", r->code);
            }
        }
    items_deleting_locked(); // the files are the user's again (or gone)
    g_revision++;
    pthread_mutex_unlock(&g_lock);
}

// One queued deletion, on the thread that does them. It measures again before it removes anything: what it removes is what the
// user was shown, and a game that registered meanwhile still stops it.
static void run_delete(int id) {
    del_t d;
    memset(&d, 0, sizeof d);
    int have = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_ndels; i++)
        if (g_dels[i].id == id) {
            g_dels[i].state = DS_RUNNING;
            d = g_dels[i];
            have = 1;
        }
    pthread_mutex_unlock(&g_lock);
    if (!have) return;
#ifndef __PROSPERO__
    const char *hold = getenv("DEBRID_TEST_DELETE_HOLD"); // host tests: a deletion waits while this file exists
    for (int i = 0; hold && i < 300 && !access(hold, F_OK); i++) usleep(100000);
#endif
    refusal r;
    memset(&r, 0, sizeof r);
    scope_t *sc = calloc(1, sizeof *sc);
    long long freed = 0;
    int removed_jobs = 0, rc = -1, touched = 0;
    if (!sc) refuse(&r, 500, "memory", "Out of memory.");
    else {
        sc->kind = d.kind;
        sc->job_id = d.job_id;
        snprintf(sc->key, sizeof sc->key, "%s", d.key);
        if (scope_build(sc, SC_RECHECK, &r)) {}
        else if (strcmp(sc->token, d.token)) refuse(&r, 409, "changed", CHANGED_TEXT);
        else if (!remove_scope(sc, &freed, &touched, &r)) {
            for (int k = 0; k < sc->njobs; k++) removed_jobs += dl_remove(sc->jobs[k]) == 0;
            rc = 0;
            plat_log("installs: deleted %s at the user's request (%lld bytes, %d downloads)", sc->kind ? sc->root : sc->key, freed, removed_jobs);
        } else
            rc = 1; // refused while removing: the items are unmarked already
    }
    if (rc < 0) plat_log("installs: not deleted: %s (%s)", d.name, r.error); // refused before anything was removed: the files are the user's again
    if (rc == 1) plat_log("installs: not all of %s was deleted: %s", d.name, r.error);
    // The note that it might not end (written when it was queued): gone when the files are, gone with the deletion when it took
    // nothing (what was there before it comes back), and kept as ended with files left when part of them is still there (remove_scope
    // wrote that when it marked what was left).
    pthread_mutex_lock(&g_lock);
    if (rc == 0) {
        pend_remove_locked(d.path);
        pend_remove_locked(d.real);
    } else if (!(rc == 1 && touched)) {
        pend_undo_locked(d.path);
        if (strcmp(d.path, d.real)) pend_undo_locked(d.real);
    }
    pthread_mutex_unlock(&g_lock);
    known_flush();
    del_record(id, rc == 0 ? DS_DONE : DS_FAILED, freed, removed_jobs, rc == 0 ? NULL : &r);
    free(sc);
}

static void *delete_thread(void *arg) {
    (void)arg;
    for (;;) {
        int id = 0;
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < g_ndels && !id; i++)
            if (g_dels[i].state == DS_QUEUED && g_dels[i].armed) id = g_dels[i].id;
        if (!id) g_del_running = 0;
        pthread_mutex_unlock(&g_lock);
        if (!id) return NULL;
        run_delete(id);
    }
}

// POST /api/installs/delete: path = an Install item's path, or job = a download's id. preview: answers what a deletion would
// take, with a token; otherwise token (from that answer) asks for it, and the answer (HTTP 202) is only that it was queued.
int smp_delete_files(const char *path, int job_id, int preview, const char *token, sbuf *out) {
    refusal r;
    memset(&r, 0, sizeof r);
    scope_t *sc = calloc(1, sizeof *sc);
    int rc = -1;
    if (!sc) refuse(&r, 500, "memory", "Out of memory.");
    else if (!preview && !token[0]) refuse(&r, 400, "no_token", "Ask what would be deleted first.");
    else {
        sc->kind = job_id > 0;
        sc->job_id = job_id;
        snprintf(sc->key, sizeof sc->key, "%s", sc->kind ? "" : path);
        snprintf(sc->want, sizeof sc->want, "%s", token);
        rc = scope_build(sc, preview ? SC_PREVIEW : SC_COMMIT, &r);
    }
    if (rc) {
        sb_puts(out, "{\"ok\":false,\"error\":");
        sb_json_str(out, r.error);
        sb_printf(out, ",\"code\":\"%s\"}", r.code);
        free(sc);
        return r.http ? r.http : 409;
    }
    int status = 200;
    if (preview) {
        sb_puts(out, "{\"ok\":true,\"preview\":true,\"token\":\"");
        sb_puts(out, sc->token);
        sb_printf(out, "\",\"kind\":\"%s\",\"name\":", sc->kind ? "job" : "item");
        sb_json_str(out, sc->name);
        sb_printf(out, ",\"bytes\":%lld,\"files\":%ld,\"folders\":%ld,\"unpacked\":%s,\"installed\":%s,\"paths\":[", sc->bytes, sc->files, sc->folders,
                  sc->unpacked ? "true" : "false", sc->installed ? "true" : "false");
        for (int i = 0; i < sc->nt; i++) {
            if (i) sb_puts(out, ",");
            sb_json_str(out, sc->t[i].path);
        }
        sb_printf(out, "],\"path_count\":%d,\"job_count\":%d,\"jobs\":[", sc->nt, sc->njobs);
        for (int i = 0; i < sc->njobs && i < SC_NAMES; i++) {
            sb_printf(out, i ? ",{\"id\":%d,\"name\":" : "{\"id\":%d,\"name\":", sc->jobs[i]);
            sb_json_str(out, sc->job_name[i]);
            sb_puts(out, "}");
        }
        sb_printf(out, "],\"item_count\":%d,\"items\":[", sc->nitems);
        for (int i = 0; i < sc->nitems; i++) {
            sb_puts(out, i ? ",{\"name\":" : "{\"name\":");
            sb_json_str(out, sc->item_name[i]);
            sb_printf(out, ",\"installed\":%s}", sc->item_installed[i] ? "true" : "false");
        }
        sb_puts(out, "]}");
    } else {
        sb_printf(out, "{\"ok\":true,\"deleting\":true,\"epoch\":%d,\"id\":%d,\"name\":", g_del_epoch, sc->del_id);
        sb_json_str(out, sc->name);
        sb_puts(out, "}");
        status = 202;
        pthread_mutex_lock(&g_lock);
        int start = !g_del_running;
        if (start) g_del_running = 1;
        pthread_mutex_unlock(&g_lock);
        if (start && plat_start_thread(delete_thread, NULL)) {
            refusal f;
            memset(&f, 0, sizeof f);
            refuse(&f, 500, "thread", "The deletion could not be started.");
            pthread_mutex_lock(&g_lock);
            g_del_running = 0;
            pend_undo_locked(sc->t[0].path);
            if (strcmp(sc->t[0].path, sc->t[0].real)) pend_undo_locked(sc->t[0].real);
            pthread_mutex_unlock(&g_lock);
            known_flush();
            del_record(sc->del_id, DS_FAILED, 0, 0, &f);
        }
    }
    free(sc);
    return status;
}

// The single Files slot is not a queue. Only a matching completed job
// permits checking the destination. Never clean the original on this path.
static void track_kraken(item *snap) {
    char target[1200], why[300] = "";
    snprintf(target, sizeof target, "%s/%s", snap->dest, base_name(snap->path));
    int result = KM_WAIT;
    int64_t now = now_ms();
    if (!snap->verifying) {
        result = km_copy_poll(snap->path, target, &snap->copy, why, sizeof why);
        if (result == KM_READY) {
            struct stat st;
            int folder = !strcmp(snap->source_type, "folder");
            if (lstat(target, &st) || (folder ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode) || st.st_size != snap->size)) {
                snprintf(why, sizeof why, "The copy is missing or incomplete.");
                result = KM_ERROR;
            } else if (folder && copy_runnable(snap->dest, base_name(snap->path), why, sizeof why)) {
                result = KM_ERROR;
            } else {
                smp_scan();
                snap->verifying = 1;
                snap->verify_deadline_ms = now + 120000;
            }
        }
    }
    if (snap->verifying) {
        result = km_registered(target, snap->title_id, snap->version, why, sizeof why);
        if (result == KM_PAUSED) snap->verify_deadline_ms = now + 120000;
        if (result == KM_WAIT && now >= snap->verify_deadline_ms) {
            result = KM_ERROR;
            snprintf(why, sizeof why, "Copied but not registered. Check the homebrew scan path and exclusions in Kraken Mount.");
        }
    }
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(snap->path);
    if (it && it->kraken && it->state == IS_INSTALLING) {
        it->copy = snap->copy;
        it->done = snap->copy.done;
        it->total = snap->copy.total;
        it->verifying = snap->verifying;
        it->verify_deadline_ms = snap->verify_deadline_ms;
        it->next_check_ms = now + (result == KM_PAUSED ? 5000 : snap->verifying ? 2500 : 1000);
        if (result == KM_ERROR) {
            finish_stopped_locked(it, why, 0);
        } else if (result == KM_READY) {
            it->confirmed = it->installed = 1;
            it->state = IS_INSTALLED;
            it->verifying = 0;
            it->note[0] = 0;
        } else if (snap->verifying) snprintf(it->note, sizeof it->note, "%s", why);
        g_revision++;
    }
    pthread_mutex_unlock(&g_lock);
}

// Confirms the installations that finished and, with the setting on, cleans up after them.
static void process_verifications(void) {
    int64_t now = now_ms();
    char paths[16][1024];
    int n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nitems && n < 16; i++)
        if ((g_items[i].verifying || (g_items[i].kraken && g_items[i].state == IS_INSTALLING)) &&
            now >= g_items[i].next_check_ms) snprintf(paths[n++], 1024, "%s", g_items[i].path);
    pthread_mutex_unlock(&g_lock);
    item *snap = n ? malloc(sizeof *snap) : NULL;
    for (int k = 0; snap && k < n; k++) {
        pthread_mutex_lock(&g_lock);
        item *it = find_item_locked(paths[k]);
        int go = it && (it->verifying || (it->kraken && it->state == IS_INSTALLING));
        if (go) *snap = *it;
        pthread_mutex_unlock(&g_lock);
        if (!go) continue;
        if (snap->kraken) {
            track_kraken(snap);
            continue;
        }
        if (!strcmp(snap->source_type, "folder") && !snap->copy_runnable) {
            // The copy is made runnable too, and read back, before anything is confirmed: ShadowMountPlus copies the modes
            // it finds, and a drive may keep its own. A copy that is not runnable is not installed, and nothing is cleaned up.
            char bad[300] = "";
            int rr = copy_runnable(snap->dest, base_name(snap->path), bad, sizeof bad);
            pthread_mutex_lock(&g_lock);
            it = find_item_locked(paths[k]);
            if (it && it->verifying && rr < 0) {
                it->verifying = 0;
                it->queued_in_smp = 0;
                it->state = IS_FAILED;
                it->confirmed = 0;
                it->cleanup = CL_OFF;
                snprintf(it->error, sizeof it->error, "%s", bad);
                g_revision++;
            } else if (it && it->verifying && rr == 0) it->copy_runnable = 1;
            pthread_mutex_unlock(&g_lock);
            if (rr < 0) {
                plat_log("installs: %s failed: %s", paths[k], bad);
                roots_dirty(snap->root);
                continue;
            }
            if (rr == 0) snap->copy_runnable = 1;
        }
        char why[300];
        long long seen = 0;
        int v = verify_item(snap, why, sizeof why, &seen);
        int del = 0;
        dl_install_settings_get(NULL, &del, NULL, 0);
        now = now_ms();
        int cleanup_now = 0;
        pthread_mutex_lock(&g_lock);
        it = find_item_locked(paths[k]);
        if (!it || !it->verifying) {
            pthread_mutex_unlock(&g_lock);
            continue;
        }
        if (v == V_SETTLING) { // the records agree: it counts once the same answer has stood for settle_ms()
            if (seen > 0 && it->settle_size == seen && it->settle_since_ms && now - it->settle_since_ms >= settle_ms()) v = V_STRICT;
            else {
                if (seen <= 0) it->settle_size = it->settle_since_ms = 0;
                else if (it->settle_size != seen) it->settle_size = seen, it->settle_since_ms = now;
                if (now < it->verify_deadline_ms) {
                    it->next_check_ms = now + 1000;
                    pthread_mutex_unlock(&g_lock);
                    continue;
                }
                v = V_INSTALLED; // out of time: installed, but not sure enough to delete anything
                if (!why[0]) snprintf(why, sizeof why, "The installation was not finished long enough to be sure.");
            }
        } else it->settle_size = it->settle_since_ms = 0;
        if (v == V_NOT_YET && now < it->verify_deadline_ms) {
            it->next_check_ms = now + 1000;
            pthread_mutex_unlock(&g_lock);
            continue;
        }
        it->verifying = 0;
        it->queued_in_smp = 0;
        if ((v == V_NOT_YET || v == V_UNKNOWN) && !it->ok_evidence) {
            it->state = IS_FAILED;
            snprintf(it->error, sizeof it->error, "ShadowMountPlus does not show this as installed.");
        } else {
            it->state = IS_INSTALLED;
            it->done = it->total;
            it->confirmed = v == V_STRICT; // the exact title and version, seen by SMP
            if (!del) it->cleanup = CL_OFF;
            else if (v == V_STRICT && it->ok_evidence) it->cleanup = CL_PENDING, cleanup_now = 1;
            else {
                it->cleanup = CL_KEPT;
                snprintf(it->kept_reason, sizeof it->kept_reason, "%s",
                         v == V_STRICT ? "The queue did not report that it finished."
                         : v == V_INSTALLED && why[0] ? why : "The installation could not be confirmed.");
            }
        }
        g_revision++;
        pthread_mutex_unlock(&g_lock);
        roots_dirty(snap->root);
        if (cleanup_now) clean_up(paths[k]);
    }
    free(snap);
}

// Looks at SMP and moves the installs along; also keeps what the title shows (queue, current job) fresh.
static void track(void) {
    int64_t now = now_ms();
    pthread_mutex_lock(&g_lock);
    int active = 0, folder_jobs = 0;
    long long ids[4] = {0};
    for (int i = 0; i < g_nitems; i++) {
        item *it = &g_items[i];
        active += item_busy(it) || it->verifying;
        if (strcmp(it->source_type, "pkg") && it->state == IS_INSTALLING && it->smp_job && folder_jobs < 4) ids[folder_jobs++] = it->smp_job;
    }
    int asked = now - g_asked_ms < 15000;
    int due = now - g_polled_ms >= (active ? 1000 : 3000);
    caps_t caps = g_caps;
    if (due && (active || asked)) g_polled_ms = now;
    else due = 0;
    pthread_mutex_unlock(&g_lock);
    if (!due) return;
    apply_streams();
    if (!caps_usable(&caps)) {
        pthread_mutex_lock(&g_lock);
        g_queue.valid = 0;
        g_cur.valid = 0;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    curjob cur, others[4];
    int ok = fetch_queue() && fetch_job(0, &cur);
    if (!ok) {
        pthread_mutex_lock(&g_lock);
        if (++g_fails >= 10) { // it has stopped answering
            for (int i = 0; i < g_nitems; i++)
                if (item_busy(&g_items[i]) && !g_items[i].token[0]) {
                    g_items[i].state = IS_FAILED;
                    snprintf(g_items[i].error, sizeof g_items[i].error, "ShadowMountPlus stopped answering.");
                    g_items[i].queued_in_smp = 0;
                }
            g_caps.checked_ms = 0;
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }
    int nothers = 0;
    for (int k = 0; k < folder_jobs; k++) {
        if (ids[k] == cur.job_id) continue;
        if (fetch_job(ids[k], &others[nothers])) nothers++;
    }
    pthread_mutex_lock(&g_lock);
    g_fails = 0;
    g_cur = cur;
    pthread_mutex_unlock(&g_lock);
    apply_smp(others, nothers);
}

// A queue that waits with nothing running (the start was refused while another job ran): start it.
static void restart_queue(void) {
    pthread_mutex_lock(&g_lock);
    int waiting = 0;
    for (int i = 0; i < g_nitems; i++) waiting += g_items[i].queued_in_smp && g_items[i].state == IS_QUEUED && !g_items[i].smp_job;
    int go = waiting && g_queue.valid && !g_queue.running && g_cur.valid && !g_cur.active && g_queue.n > 0;
    pthread_mutex_unlock(&g_lock);
    if (go) start_queue();
}

// ---------- the worker ----------

// Which finished downloads there are, and listing the ones that are new or changed. The roots come from the jobs of the
// Downloads list and from the list of kept outputs (what stays on the Install screen), so an output whose job was
// removed is still there. It is not done again while nothing changed: the jobs (dl_outputs_signature), a request to list
// something again, the answer of ShadowMountPlus being there or not, or ROOTS_REFRESH_MS.
static void update_roots(void) {
    caps_t caps;
    caps_copy(&caps);
    unsigned sig = dl_outputs_signature();
    int64_t now = now_ms();
    pthread_mutex_lock(&g_lock);
    if (g_rescan_pending && now - g_rescan_ms >= RESCAN_MIN_MS) rescan_locked();
    int need = !g_roots_valid || sig != g_roots_sig || now - g_roots_ms >= ROOTS_REFRESH_MS;
    for (int i = 0; i < g_nroots && !need; i++) {
        const root_t *r = &g_roots[i];
        need = r->ready && (!r->mode || r->dirty || (r->mode == 2 && caps_usable(&caps)) || (r->mode == 1 && !caps_usable(&caps)));
    }
    known_t *known = need ? malloc((size_t)(g_nknown ? g_nknown : 1) * sizeof *known) : NULL;
    int nknown = 0;
    if (known) {
        memcpy(known, g_known, (size_t)g_nknown * sizeof *known);
        nknown = g_nknown;
    }
    char (*dismissed)[1024] = need ? malloc((size_t)(g_ndismissed ? g_ndismissed : 1) * sizeof *dismissed) : NULL;
    int ndismissed = 0;
    if (dismissed) {
        memcpy(dismissed, g_dismissed, (size_t)g_ndismissed * sizeof *dismissed);
        ndismissed = g_ndismissed;
    }
    pthread_mutex_unlock(&g_lock);
    if (!need || !known || !dismissed) {
        free(known);
        free(dismissed);
        return;
    }
    // What the kept outputs and dismissed items still have on disk.
    int known_there[MAX_KNOWN], gone_dismissed[MAX_DISMISSED];
    struct stat st;
    for (int i = 0; i < nknown; i++) known_there[i] = !lstat(known[i].root, &st);
    for (int i = 0; i < ndismissed; i++) gone_dismissed[i] = lstat(dismissed[i], &st) != 0;

    int n = 0, nn = 0;
    dl_output *o = dl_outputs(&n);
    root_t *nr = calloc(MAX_ROOTS, sizeof *nr);
    int todo[MAX_ROOTS], ntodo = 0;
    if (!nr) {
        free(o);
        free(known);
        free(dismissed);
        return;
    }
    for (int i = 0; o && i < n; i++) {
        root_t *r = NULL;
        for (int k = 0; k < nn && !r; k++)
            if (!strcmp(nr[k].path, o[i].root)) r = &nr[k];
        if (!r) {
            if (nn == MAX_ROOTS) continue;
            r = &nr[nn++];
            snprintf(r->path, sizeof r->path, "%s", o[i].root);
            snprintf(r->folder, sizeof r->folder, "%s", o[i].folder);
            r->root_is_file = o[i].root_is_file;
            r->ready = 1;
            r->first_job = o[i].id;
        }
        if (o[i].id < r->first_job) r->first_job = o[i].id;
        if (!o[i].ready) {
            r->ready = 0;
            if (!r->busy[0]) snprintf(r->busy, sizeof r->busy, "%s", o[i].busy);
        }
    }
    free(o);
    pthread_mutex_lock(&g_lock);
    for (int k = 0; k < nknown; k++) { // the kept outputs no job stands behind
        int live = 0;
        for (int i = 0; i < nn && !live; i++) live = !strcmp(nr[i].path, known[k].root);
        if (!known_there[k]) known_remove_locked(known[k].root);
        else if (!live && nn < MAX_ROOTS) {
            root_t *r = &nr[nn++];
            snprintf(r->path, sizeof r->path, "%s", known[k].root);
            snprintf(r->folder, sizeof r->folder, "%s", known[k].folder);
            r->root_is_file = known[k].root_is_file;
            r->ready = r->remembered = 1;
        }
    }
    for (int i = 0; i < ndismissed; i++) // a dismissed item whose file is gone is forgotten
        if (gone_dismissed[i]) {
            int at = dismissed_find_locked(dismissed[i]);
            if (at >= 0) {
                memmove(g_dismissed[at], g_dismissed[at + 1], (size_t)(g_ndismissed - at - 1) * sizeof g_dismissed[0]);
                g_ndismissed--;
                g_known_dirty = 1;
            }
        }
    for (int i = 0; i < nn; i++)
        for (int k = 0; k < g_nroots; k++)
            if (!strcmp(nr[i].path, g_roots[k].path)) nr[i].mode = g_roots[k].mode, nr[i].dirty = g_roots[k].dirty;
    memcpy(g_roots, nr, sizeof nr[0] * (size_t)nn);
    g_nroots = nn;
    g_roots_sig = sig;
    g_roots_valid = 1;
    g_roots_ms = now;
    // Items of downloads that went away or are being worked on again are dropped, unless an install uses them.
    for (int i = g_nitems - 1; i >= 0; i--) {
        item *it = &g_items[i];
        int keep = 0;
        for (int k = 0; k < nn; k++)
            if (!strcmp(g_roots[k].path, it->root) && g_roots[k].ready) keep = 1;
        if (!keep && !item_busy(it) && !it->verifying && it->cleanup != CL_DELETED) {
            drop_item_locked(i);
            g_revision++;
        }
    }
    for (int i = 0; i < nn; i++) {
        root_t *r = &g_roots[i];
        if (r->ready && (!r->mode || r->dirty || (r->mode == 2 && caps_usable(&caps)) || (r->mode == 1 && !caps_usable(&caps)))) todo[ntodo++] = i;
    }
    pthread_mutex_unlock(&g_lock);
    free(nr);
    free(known);
    free(dismissed);
    known_flush();
    for (int i = 0; i < ntodo; i++) classify_root(todo[i]);
}

// With the setting on, PKGs that turned up in a finished download go into the install queue, bases first.
static void auto_install_pass(void) {
    int auto_on = 0;
    dl_install_settings_get(&auto_on, NULL, NULL, 0);
    caps_t caps;
    caps_copy(&caps);
    if (!auto_on || (!caps_usable(&caps) && !caps.kraken)) return;
    char paths[32][1024];
    int rank[32], n = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nitems && n < 32; i++) {
        item *it = &g_items[i];
        int base;
        if (caps.kraken && !it->title_id[0]) continue; // unknown files need an explicit choice
        if (it->auto_tried || item_deleting_locked(it) || it->state != IS_READY || strcmp(it->source_type, "pkg") || it->rel || base_status_locked(it, &base) == 2) continue;
        it->auto_tried = 1;
        snprintf(paths[n], 1024, "%s", it->path);
        rank[n] = !strcmp(it->kind, "patch") ? 1 : !strcmp(it->kind, "dlc") ? 2 : 0;
        n++;
    }
    pthread_mutex_unlock(&g_lock);
    for (int a = 1; a < n; a++) // bases, then patches, then DLC
        for (int b = a; b > 0 && rank[b] < rank[b - 1]; b--) {
            char t[1024];
            int tr = rank[b];
            memcpy(t, paths[b], sizeof t), memcpy(paths[b], paths[b - 1], sizeof t), memcpy(paths[b - 1], t, sizeof t);
            rank[b] = rank[b - 1], rank[b - 1] = tr;
        }
    for (int i = 0; i < n; i++) {
        refusal r;
        memset(&r, 0, sizeof r);
        if (add_checked(paths[i], NULL, 0, 0, 1, &r) && strcmp(r.code, "in_progress")) item_set_failed(paths[i], r.error);
        else plat_log("installs: %s added automatically", paths[i]);
    }
}

static void *worker(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        if (!g_nactions && !g_dests_want) {
            struct timespec ts;
            now_plus(&ts, 1000);
            pthread_cond_timedwait(&g_cv, &g_lock, &ts);
        }
        pthread_mutex_unlock(&g_lock);
        caps_refresh();
        for (;;) {
            action_t a;
            pthread_mutex_lock(&g_lock);
            if (!g_nactions) {
                pthread_mutex_unlock(&g_lock);
                break;
            }
            a = g_actions[0];
            memmove(&g_actions[0], &g_actions[1], (size_t)(--g_nactions) * sizeof g_actions[0]);
            pthread_mutex_unlock(&g_lock);
            if (a.type == ACT_INSTALL) run_install(a.path);
            else if (a.type == ACT_CANCEL) run_cancel(a.path);
        }
        update_roots();
        auto_install_pass();
        pthread_mutex_lock(&g_lock);
        int want = g_dests_want;
        pthread_mutex_unlock(&g_lock);
        if (want) dests_refresh();
        track();
        process_verifications();
        dl_check_images();
        restart_queue();
    }
    return NULL;
}

void smp_init(void) {
    pthread_mutex_lock(&g_lock);
    if (!g_items) g_items = calloc(MAX_ITEMS, sizeof *g_items);
    int start = g_items && !g_started;
    if (start) g_started = 1;
    pthread_mutex_unlock(&g_lock);
    if (start) {
        struct timespec ts; // the ids of the deletions start at 1 with each run: this says which run they are of
        clock_gettime(CLOCK_REALTIME, &ts);
        g_del_epoch = (int)(((long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 + (long long)getpid()) % 2000000000) + 1;
        known_load(); // what the Install screen kept before this start
    }
    if (start && plat_start_thread(worker, NULL)) plat_log("installs: the worker did not start");
}

// ---------- art ----------

static void send_json_error(int fd, int status, const char *msg) {
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":false,\"error\":");
    sb_json_str(&b, msg);
    sb_puts(&b, "}");
    http_send_json(fd, status, &b);
    sb_free(&b);
}

static const char *image_type(const unsigned char *d, size_t n) {
    if (n > 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (n > 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff) return "image/jpeg";
    return NULL;
}

// GET /api/installs/icon?path=: the icon0 of a package or game folder, fetched from ShadowMountPlus.
void smp_icon(http_req *r) {
    char path[1100] = "", real[PATH_MAX], root[1800];
    form_get(r->query, "path", path, sizeof path);
    item *snap = malloc(sizeof *snap);
    if (!snap) return;
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(path);
    int found = it != NULL;
    if (found) *snap = *it;
    pthread_mutex_unlock(&g_lock);
    caps_t caps;
    caps_copy(&caps);
    refusal rf;
    memset(&rf, 0, sizeof rf);
    if (!found) send_json_error(r->fd, 404, "That is not something that can be installed.");
    else if (locate(path, real, sizeof real, root, sizeof root, &rf)) send_json_error(r->fd, rf.http, rf.error);
    else if (!caps.ok || !snap->has_icon || !snap->via_smp) send_json_error(r->fd, 404, "There is no icon for this.");
    else {
        char ep[1100], rev[200], q[3800];
        url_encode(path, ep, sizeof ep);
        url_encode(snap->icon_rev, rev, sizeof rev);
        snprintf(q, sizeof q, "path=%s&v=%s%s", ep, rev, !strcmp(snap->source_type, "folder") ? "&source_type=folder" : "");
        smp_resp resp;
        smp_call("packages/icon", 1, q, ICON_CAP, &resp);
        const char *type = resp.ok && resp.body.data ? image_type((const unsigned char *)resp.body.data, resp.body.len) : NULL;
        if (type) http_send(r->fd, 200, type, resp.body.data, resp.body.len, NULL);
        else send_json_error(r->fd, 404, "There is no icon for this.");
        resp_free(&resp);
    }
    free(snap);
}

// GET /api/installs/art?path=&kind=pic0|pic1: the background picture of a game folder, read from its sce_sys folder.
// Only .png is served; a .dds picture is not something the title can show.
void smp_art(http_req *r) {
    char path[1100] = "", kind[8] = "", real[PATH_MAX], root[1800];
    form_get(r->query, "path", path, sizeof path);
    form_get(r->query, "kind", kind, sizeof kind);
    pthread_mutex_lock(&g_lock);
    item *it = find_item_locked(path);
    int is_folder = it && !strcmp(it->source_type, "folder");
    pthread_mutex_unlock(&g_lock);
    refusal rf;
    memset(&rf, 0, sizeof rf);
    if (strcmp(kind, "pic0") && strcmp(kind, "pic1")) { send_json_error(r->fd, 400, "kind must be pic0 or pic1"); return; }
    if (!is_folder) { send_json_error(r->fd, 404, "That is not a game folder."); return; }
    if (locate(path, real, sizeof real, root, sizeof root, &rf)) { send_json_error(r->fd, rf.http, rf.error); return; }
    char file[PATH_MAX + 32], rfile[PATH_MAX];
    snprintf(file, sizeof file, "%s/sce_sys/%s.png", real, kind);
    if (!realpath(file, rfile) || !inside(real, rfile)) { send_json_error(r->fd, 404, "There is no picture."); return; }
    int fd = open(rfile, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (off_t)ART_CAP) {
        if (fd >= 0) close(fd);
        { send_json_error(r->fd, 404, "There is no picture."); return; }
    }
    unsigned char *buf = malloc((size_t)st.st_size);
    ssize_t got = buf ? read(fd, buf, (size_t)st.st_size) : -1;
    close(fd);
    if (got == st.st_size && image_type(buf, (size_t)got)) http_send(r->fd, 200, image_type(buf, (size_t)got), buf, (size_t)got, NULL);
    else send_json_error(r->fd, 404, "There is no picture.");
    free(buf);
}

#ifndef __PROSPERO__
// Host tests: try to send a request to an endpoint (the allow-list must refuse the ones it does not list), and
// try the remover on paths it must refuse. Never built for the console.
int smp_selftest_call(const char *endpoint, int get) {
    smp_resp r;
    smp_call(endpoint, get, get ? "" : "{}", 4096, &r);
    int http = r.http;
    resp_free(&r);
    return http;
}

int smp_selftest_remove(const char *folder, const char *root, const char *path, char *why, size_t wlen) {
    return remove_download(folder, root, path, why, wlen);
}

int smp_selftest_runnable(const char *folder, const char *root, const char *path, char *why, size_t wlen) {
    return make_runnable(folder, root, path, why, wlen);
}

int smp_selftest_copy_runnable(const char *home, const char *name, char *why, size_t wlen) {
    return copy_runnable(home, name, why, wlen);
}
#endif
