// Streaming to the PS5's package installer: a TorBox/Real-Debrid/Premiumize file is offered at
// http://127.0.0.1:<port>/stream/<token>/<name> with HTTP byte ranges, and the system installer (asked by the installer
// helper, for the queue in instqueue.c) pulls the package from there while it installs, so the package is never stored on
// the console. Each request is passed on to the provider's direct link; when the link expires or
// drops part-way, it is unrestricted again and the transfer continues where it stopped, unseen by the installer.
// Direct links stay in memory only and are never logged.
#include "app.h"

#include <curl/curl.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_STREAMS 8
#define MAX_TRIES 8 // upstream attempts per installer request
#define UNCONFIRMED "Sent to the PS5, but the result could not be confirmed."

typedef struct {
    char token[33];
    char kind[12]; // rd, pm, pmfile, ad, url, or TorBox's torrents/webdl/usenet (link "item:file")
    char *link;    // hoster link (rd/pm/ad), a cloud file's id (pmfile), "item:file" (TorBox) or the direct URL (url)
    char *direct; // current direct link, memory only
    char name[256];
    int64_t size, served, created_ms, last_ms;
    int requests, active;
    // Read-ahead window (see ra_thread): RA_WIN chunks from chunk `base` on, fetched ahead of the installer.
    struct rablock *win;
    int64_t base;
    int64_t debt_ms; // requests to the service, see request_go_locked
    int64_t pos[4]; // where the installer's open requests are reading, -1 = free
    int ra_running, ra_quit; // ra_quit: asked to stop (its install is over, or its place is needed)
    int stopping;            // Stop pressed in the page: answer no more requests, then remove the stream
    int64_t gone_ms;         // when the installer last closed a connection in the middle of a transfer
    pthread_cond_t cv;
    // Speeds over the last ~20 s: the installer pulls in bursts (~900 MB at loopback speed, then ~5 s unpacking),
    // so shorter windows swing between ~15 and ~190 MB/s. What it pulled, and what the read-ahead fetched.
#define SP_RING 21
    double speed, net_speed;
    int64_t linked_ms; // when a new link was last asked for
    int64_t ra_fetched, ahead; // bytes fetched by the read-ahead so far / ready ahead of the installer
    int64_t sp_ms[SP_RING], sp_served[SP_RING], sp_fetched[SP_RING]; // 1 s samples (ring), sp_n of them
    char sp_ps5[SP_RING];      // in the same samples: was it the PS5 that everything waited for (ps5_slower)
    int conns, conns_busy;     // the read-ahead's connections: how many it may use, how many are at work
    int ps5_slower;            // at least half have nothing to do, because enough is ready for the PS5
    int sp_n;
    int64_t saved_served, saved_ms; // `served` survives restarts (streams.tsv); when it was last saved
    int end_seen;                   // the installer read the file's end late in the install
    int restored;                   // restored mid-install: the installer's next big read shows where it is
    int ins;                        // the install's state (instqueue.c); 2 = installing: the PS5 pulls the package
    int owned;                      // an install in the queue: the queue says when it is over
    int outcome;                    // STREAM_*
    char ins_status[24], ins_err[300], content_id[48];
    int64_t ins_done, ins_total, ins_started_ms, ins_finished_ms, ins_report_ms;
} stream_t;

static pthread_once_t g_monitor_once = PTHREAD_ONCE_INIT;
static void start_monitor(void); // finishes installs (defined with the install code below)
static void clear_slot_locked(stream_t *s);

static stream_t g_streams[MAX_STREAMS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static void save_streams_locked(void) {
    char path[600], tmp[620];
    snprintf(path, sizeof path, "%s/streams.tsv", plat_app_dir());
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < MAX_STREAMS; i++) {
        stream_t *s = &g_streams[i];
        if (s->token[0]) // hoster links only, like queue.tsv: never the direct link
            fprintf(f, "%s\t%s\t%lld\t%lld\t%s\t%s\t%d\t%s\t%lld\n", s->token, s->kind, (long long)s->size,
                    (long long)s->last_ms, s->name, s->link ? s->link : "", s->ins,
                    s->content_id[0] ? s->content_id : "-", (long long)s->served);
    }
    fclose(f);
    rename(tmp, path);
}

// Streams survive a server restart: an install in progress keeps its URL, and the direct link is fetched again on
// the next request.
void stream_init(void) {
    char path[600];
    snprintf(path, sizeof path, "%s/streams.tsv", plat_app_dir());
    FILE *f = fopen(path, "r");
    if (!f) return;
    char *line = malloc(16384);
    int n = 0;
    pthread_mutex_lock(&g_lock);
    while (line && n < MAX_STREAMS && fgets(line, 16384, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *field[9];
        int k = 0;
        for (char *p = line, *save; k < 9 && (field[k] = strtok_r(k ? NULL : p, "\t", &save)); k++) {}
        if (k < 6 || strlen(field[0]) != 32) continue;
        stream_t *s = &g_streams[n++];
        memset(s, 0, sizeof *s);
        pthread_cond_init(&s->cv, NULL);
        for (int i = 0; i < 4; i++) s->pos[i] = -1;
        snprintf(s->token, sizeof s->token, "%s", field[0]);
        snprintf(s->kind, sizeof s->kind, "%s", field[1]);
        s->size = atoll(field[2]);
        snprintf(s->name, sizeof s->name, "%s", field[4]);
        s->link = strdup(field[5]);
        s->created_ms = s->last_ms = plat_now_ms();
        s->ins = k > 6 ? atoi(field[6]) : 0;
        if (k > 7 && strcmp(field[7], "-")) snprintf(s->content_id, sizeof s->content_id, "%s", field[7]);
        if (k > 8) s->served = s->saved_served = atoll(field[8]); // progress so far (approximate after a restart)
        if (s->ins == 1) { // the helper never picked it up before the restart
            s->ins = 4;
            snprintf(s->ins_err, sizeof s->ins_err, "the server restarted before the install started: try again");
        }
        s->ins_report_ms = plat_now_ms(); // an install in progress keeps reporting to the new server
        s->ins_started_ms = s->created_ms; // its real start is not kept: count time from the restart
        if (s->ins == 2) s->restored = 1;
    }
    pthread_mutex_unlock(&g_lock);
    free(line);
    fclose(f);
    if (n) plat_log("streams: %d restored", n);
    int running = 0;
    for (int i = 0; i < n; i++) running |= g_streams[i].ins == 2;
    if (running) pthread_once(&g_monitor_once, start_monitor); // an install in progress keeps going
}

static int server_port(void) {
    return httpd_port();
}

void stream_token(char out[33]) {
    unsigned char r[16];
    int f = open("/dev/urandom", O_RDONLY);
    ssize_t n = f >= 0 ? read(f, r, sizeof r) : -1;
    if (f >= 0) close(f);
    if (n != (ssize_t)sizeof r) {
        uint64_t x = (uint64_t)plat_now_us() ^ ((uint64_t)getpid() << 32) ^ (uint64_t)(uintptr_t)&r;
        for (int i = 0; i < 16; i++) {
            x = x * 6364136223846793005ULL + 1442695040888963407ULL;
            r[i] = (unsigned char)(x >> 56);
        }
    }
    for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", r[i]);
}

static int is_tb_kind(const char *kind) {
    return !strcmp(kind, "torrents") || !strcmp(kind, "webdl") || !strcmp(kind, "usenet");
}

// kind "rd"/"pm"/"ad": turn the hoster link into a direct one; "pmfile": a Premiumize cloud file's link; TorBox kinds:
// request a link for "item:file"; "url": as it is.
static int resolve(const inst_source *src, char *direct, size_t dlen, char *name, size_t nlen, char *err, size_t errlen) {
    const char *kind = src->kind, *link = src->link;
    int permanent = 0, chunks = 0;
    if (is_tb_kind(kind)) {
        long long item = -1, file = -1;
        if (sscanf(link, "%lld:%lld", &item, &file) != 2) {
            snprintf(err, errlen, "bad TorBox file");
            return -1;
        }
        return tb_request_link(kind, item, file, direct, dlen, err, errlen);
    }
    if (!strcmp(kind, "rd")) return rd_unrestrict(link, direct, dlen, name, nlen, &chunks, NULL, &permanent, err, errlen);
    if (!strcmp(kind, "pmgfs")) {
        // Keep the content index with the original hoster link across
        // preflight, queue persistence, relinks and ranged reads.
        char *end;
        long idx = strtol(link, &end, 10);
        if (end == link || idx < 0 || idx > 100000 || strncmp(end, ":https://", 9)) {
            snprintf(err, errlen, "Invalid Premiumize file selection.");
            return -1;
        }
        if (pm_unlock(end + 1, idx, direct, dlen, name, nlen, &permanent, err, errlen)) return -1;
        if (pm_energy_link(direct) && strcmp(end + 1, direct)) return 0;
        direct[0] = 0;
        snprintf(err, errlen, "Premiumize could not resolve this host link.");
        return -1;
    }
    if (!strcmp(kind, "pm")) return pm_unlock(link, -1, direct, dlen, name, nlen, &permanent, err, errlen);
    if (!strcmp(kind, "pmfile")) return pm_file_link(link, direct, dlen, name, nlen, &permanent, err, errlen);
    if (!strcmp(kind, "ad"))
        return ad_unlock(link, src->patient ? AD_PATIENT_S : AD_PRESSED_S, src->keep_on, src->ud, direct, dlen, name, nlen, NULL, &permanent, err, errlen);
    snprintf(direct, dlen, "%s", link);
    return 0;
}

// ---------- how each service's servers are asked ----------
//
// How each service's servers are asked. Measured on a PS5 with the engine below (2026-12-26, wired, 1 Gbit/s, from the
// Netherlands): TorBox 16 connections, about 110 MB/s (3: 50); Real-Debrid 8, 110 (4: 104), and it closes the connection after
// each request; Premiumize 8 with requests as long as possible, 65 (6 with 32 MiB: 33), because it starts one request after
// another, and with 12 it leaves some without an answer. None of these refused a single request, and more were never faster
// (TorBox 24: 116 and 116), so there are never more than these. AllDebrid filled the line
// with 4 (98 MB/s; 8: 95, 12: 93, 16: 85), so it starts with 4; up to 8 are there for a longer way to its servers. With fewer when a
// server does not take them: see tuner.
#define RA_CHUNK (4ll * 1024 * 1024)
#define MAX_CONNS 16
#define NO_ANSWER_S 8L // a server that says nothing for this long does not answer
#define NEW_LINK_MS 5000 // from one new link of a stream to the next, at least
#define JUST_LINKED_MS 60000
#define CRAWL_MS 3000 // a connection is judged over this long
#define CRAWL_BEHIND (128ll * 1024 * 1024) // so much ready behind what it holds: the others do get their bytes

typedef struct {
    const char *name; // "" = any other server
    int most, conns;  // connections: never more than were measured without a refusal; to start with (what the last install found best)
    int run_min, run; // chunks a request asks for, at least and at most
} service;
static service k_torbox = {"TorBox", 16, 16, 8, 16}, k_premiumize = {"Premiumize", CONNS_PM, CONNS_PM, 32, 32},
               k_rd = {"Real-Debrid", 8, 8, 8, 16}, k_alldebrid = {"AllDebrid", CONNS_AD, 4, 8, 16}, k_any = {"", 6, 6, 1, 8};
_Static_assert(CONNS_PM <= MAX_CONNS && CONNS_AD <= MAX_CONNS, "more connections than there is room for");

static service *service_of(const char *kind, const char *direct) {
    if (is_tb_kind(kind)) return &k_torbox;
    if (!strcmp(kind, "rd")) return &k_rd;
    if (!strcmp(kind, "pm") || !strcmp(kind, "pmgfs") || !strcmp(kind, "pmfile")) return &k_premiumize;
    if (!strcmp(kind, "ad")) return &k_alldebrid;
    if (direct && net_is_torbox_cdn(direct)) return &k_torbox;
    if (direct && net_is_rd_cdn(direct)) return &k_rd;
    if (direct && net_is_ad_cdn(direct)) return &k_alldebrid;
    return direct && net_is_pm_cdn(direct) ? &k_premiumize : &k_any;
}

// Not one request more than a service takes: REQ_BURST at once, then one for each REQ_EVERY_MS gone by. TorBox's servers stopped
// answering after ~250 requests in 6 s and refused every connection for minutes; Real-Debrid's reset them after as many.
// REQ_READER of them are only for what the installer waits for. 1 = it may go, and is counted (g_lock held).
#define REQ_BURST 32
#define REQ_EVERY_MS 500
#define REQ_READER 4
static int request_go_locked(stream_t *s, const service *sv, int waited_for) {
    if (!sv->name[0]) return 1;
    int64_t now = plat_now_ms();
    if (s->debt_ms < now) s->debt_ms = now;
    if (s->debt_ms - now > (REQ_BURST - 1 - (waited_for ? 0 : REQ_READER)) * REQ_EVERY_MS) return 0;
    s->debt_ms += REQ_EVERY_MS;
    return 1;
}

// Did the server not answer at all, as one does that takes no more connections? (came: bytes it had sent)
static int server_silent(CURLcode rc, int64_t came) {
    return rc == CURLE_COULDNT_CONNECT || rc == CURLE_SSL_CONNECT_ERROR ||
           (!came && (rc == CURLE_GOT_NOTHING || rc == CURLE_OPERATION_TIMEDOUT || rc == CURLE_RECV_ERROR || rc == CURLE_SEND_ERROR));
}

typedef struct {
    int64_t total;
} size_probe;

static size_t probe_hdr(char *p, size_t sz, size_t n, void *ud) {
    size_probe *s = ud;
    size_t len = sz * n;
    if (len > 14 && !strncasecmp(p, "content-range:", 14)) {
        const char *slash = memchr(p, '/', len);
        if (slash) s->total = strtoll(slash + 1, NULL, 10);
    }
    return len;
}

// Stops after the first bytes: some servers (Real-Debrid's) answer "bytes=0-0" with the rest of the file.
static size_t first_bytes_only(char *p, size_t sz, size_t n, void *ud) {
    (void)p, (void)sz, (void)n, (void)ud;
    return 0;
}

// The file size from a request for its first bytes; -1 if the server does not give a part of it (the installer needs parts).
// silent: it did not answer at all.
static int64_t ask_size(const char *url, const char *range, int *silent, long *answer, char *err, size_t errlen) {
    CURL *c = curl_easy_init();
    *silent = 0, *answer = 0;
    if (!c) return -1;
    size_probe s = {-1};
    net_apply_dl(c, NULL); // HTTP/1.1, like the downloader's probe (HTTP/2 stalled on Real-Debrid's servers)
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_RANGE, range);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, probe_hdr);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &s);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, first_bytes_only);
    CURLcode rc = (CURLcode)net_doh_perform(c, url);
    if (rc == CURLE_WRITE_ERROR) rc = CURLE_OK; // stopped on purpose
    char *final_url = NULL, host[128];
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, answer);
    curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &final_url);
    net_host_of(final_url ? final_url : url, host, sizeof host);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) {
        *silent = server_silent(rc, 0);
        snprintf(err, errlen, "%s", curl_easy_strerror(rc));
        plat_log("before an install: the file server %s did not answer (%s)", host[0] ? host : "-", err);
        return -1;
    }
    if (*answer == 206 && s.total > 0) return s.total;
    if (*answer == 200 || *answer == 206)
        snprintf(err, errlen, "The file server gives this file only as a whole, so it cannot be installed while it downloads. Download it instead.");
    else snprintf(err, errlen, "The file server did not give the file (HTTP %ld). Try again in a minute.", *answer);
    plat_log("before an install: the file server %s answered HTTP %ld to bytes=%s", host[0] ? host : "-", *answer, range);
    return -1;
}

static int64_t remote_size(const char *url, int *silent, char *err, size_t errlen) {
    long answer;
    int64_t size = ask_size(url, "0-0", silent, &answer, err, errlen);
    return size < 0 && answer == 400 ? ask_size(url, "0-1023", silent, &answer, err, errlen) : size; // some refuse to give one byte
}

// A new TorBox link can name a server that failed a moment ago: another one then, if there is one.
static void leave_failed_server(const char *kind, char *direct, size_t dlen) {
    char *next = is_tb_kind(kind) && tbs_passed_over(direct) ? malloc(dlen) : NULL;
    if (next && tbs_elsewhere(direct, 0, next, dlen)) snprintf(direct, dlen, "%s", next);
    free(next);
}

#define ASK_AGAIN 2 // times that a server is asked again for the size, after one second and then after two

int stream_resolve(const inst_source *src, char *direct, size_t dlen, char *name, size_t nlen, int64_t *size, char *err,
                   size_t errlen) {
    const char *kind = src->kind, *link = src->link;
    if (strcmp(kind, "rd") && strcmp(kind, "pm") && strcmp(kind, "pmgfs") && strcmp(kind, "pmfile") && strcmp(kind, "ad") && strcmp(kind, "url") && !is_tb_kind(kind)) {
        snprintf(err, errlen, "kind must be rd, pm, pmfile, ad, url, torrents, webdl or usenet");
        return -1;
    }
    if (!is_tb_kind(kind) && strcmp(kind, "pmfile") && strcmp(kind, "pmgfs") && strncmp(link, "http://", 7) && strncmp(link, "https://", 8)) {
        snprintf(err, errlen, "the link must start with http:// or https://");
        return -1;
    }
    if (resolve(src, direct, dlen, name, nlen, err, errlen)) return -1;
    leave_failed_server(kind, direct, dlen);
    int silent = 0, again = 0;
    for (int tries = 0; tries < 6; tries++) {
        if ((*size = remote_size(direct, &silent, err, errlen)) >= 0) return 0;
        // A server that is busy, or that has yet to find a file added a moment ago, mostly gives it when it is asked again; after that
        // another one of TorBox's may have it.
        char *next = (silent || again) && is_tb_kind(kind) ? malloc(dlen) : NULL;
        int found = next && tbs_elsewhere(direct, 1, next, dlen);
        if (found) snprintf(direct, dlen, "%s", next);
        free(next);
        if (found) continue;
        if (silent || again == ASK_AGAIN) break;
        plat_sleep_ms(1000 * ++again);
    }
    memset(direct, 0, dlen);
    return -1;
}

void stream_name(const char *kind, const char *link, const char *hint, char *name, size_t len) {
    snprintf(name, len, "%s", hint);
    if (!name[0] && strcmp(kind, "file") && !is_tb_kind(kind)) { // the last path part of the link
        const char *q = strstr(link, "://");
        const char *path = q ? strchr(q + 3, '/') : NULL;
        if (path) {
            size_t end = strcspn(path, "?#");
            const char *s = path + end;
            while (s > path && s[-1] != '/') s--;
            snprintf(name, len, "%.*s", (int)(path + end - s), s);
            url_decode(name);
        }
    }
    sanitize_name(name);
    if (!name[0]) snprintf(name, len, "package.pkg");
}

// token: "" for a new one. A local source is kind "file", its link the path of a file on this console (made by the service itself
// for a download it installs, never from a request) and nothing is fetched from anywhere. owned: made for an install in the queue.
static int create_impl(const inst_source *src, char token[33], char *err, size_t errlen, int owned) {
    const char *kind = src->kind, *link = src->link;
    char *direct = NULL, name[256] = "";
    int64_t size = -1;
    if (src->local) {
        struct stat st;
        if (stat(link, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            snprintf(err, errlen, "the package file is missing or empty");
            return -1;
        }
        size = st.st_size;
    } else {
        direct = malloc(4096);
        if (!direct) return -1;
        if (stream_resolve(src, direct, 4096, name, sizeof name, &size, err, errlen)) {
            free(direct);
            return -1;
        }
    }
    char shown[256];
    stream_name(kind, link, src->name[0] ? src->name : name, shown, sizeof shown);
    if (!token[0]) stream_token(token);
    pthread_mutex_lock(&g_lock);
    stream_t *slot = NULL;
    for (int i = 0; i < MAX_STREAMS; i++) {
        stream_t *s = &g_streams[i];
        if (!s->token[0]) {
            slot = s;
            break;
        }
        if (!s->active && !s->ra_running && s->ins != 1 && s->ins != 2 && (!slot || s->last_ms < slot->last_ms))
            slot = s; // the oldest idle one, never a running install
    }
    if (!slot) {
        for (int i = 0; i < MAX_STREAMS; i++) // one that nobody reads gives up what it holds: there is a place soon
            if (!g_streams[i].active && g_streams[i].ins != 1 && g_streams[i].ins != 2) g_streams[i].ra_quit = 1;
        pthread_mutex_unlock(&g_lock);
        if (direct) memset(direct, 0, 4096), free(direct);
        snprintf(err, errlen, "too many streams in use");
        return STREAM_NO_PLACE;
    }
    free(slot->link);
    if (slot->direct) memset(slot->direct, 0, strlen(slot->direct)), free(slot->direct);
    if (slot->token[0]) pthread_cond_destroy(&slot->cv);
    memset(slot, 0, sizeof *slot);
    pthread_cond_init(&slot->cv, NULL);
    for (int i = 0; i < 4; i++) slot->pos[i] = -1;
    snprintf(slot->token, sizeof slot->token, "%s", token);
    snprintf(slot->kind, sizeof slot->kind, "%s", kind);
    snprintf(slot->name, sizeof slot->name, "%s", shown);
    slot->link = strdup(link);
    slot->direct = direct;
    slot->size = size;
    slot->created_ms = slot->last_ms = slot->ins_started_ms = slot->ins_report_ms = plat_now_ms();
    slot->owned = owned;
    slot->ins = owned ? 2 : 0;
    save_streams_locked();
    pthread_mutex_unlock(&g_lock);
    plat_log("stream %.8s: %s, %lld bytes", token, shown, (long long)size);
    return 0;
}

static stream_t *find_locked(const char *token) {
    for (int i = 0; i < MAX_STREAMS; i++)
        if (g_streams[i].token[0] && !strcmp(g_streams[i].token, token)) return &g_streams[i];
    return NULL;
}

static void stream_url(const char *token, const char *name, char *out, size_t len) {
    char ename[800];
    url_encode(name, ename, sizeof ename);
    snprintf(out, len, "http://127.0.0.1:%d/stream/%s/%s", server_port(), token, ename);
}

int stream_create(const char *kind, const char *link, const char *name_hint, sbuf *out, char *token_out, char *err,
                  size_t errlen) {
    char token[33] = "", url[1200];
    stream_view v;
    inst_source src = {.link = (char *)link};
    snprintf(src.kind, sizeof src.kind, "%s", kind);
    snprintf(src.name, sizeof src.name, "%s", name_hint ? name_hint : "");
    if (create_impl(&src, token, err, errlen, 0)) return -1;
    if (stream_get(token, &v)) {
        snprintf(err, errlen, "stream lost");
        return -1;
    }
    if (token_out) snprintf(token_out, 33, "%s", token);
    stream_url(token, v.name, url, sizeof url);
    sb_printf(out, "{\"ok\":true,\"token\":\"%s\",\"size\":%lld,\"name\":", token, v.size);
    sb_json_str(out, v.name);
    sb_printf(out, ",\"url\":\"%s\"}", url);
    return 0;
}

int stream_open(const char *token, const inst_source *src, char *url, size_t urllen, char *err, size_t errlen) {
    char tok[33];
    stream_view v;
    snprintf(tok, sizeof tok, "%s", token);
    int rc = stream_get(token, &v) ? create_impl(src, tok, err, errlen, 1) : 0;
    if (rc) return rc;
    stream_adopt(token);
    if (stream_get(token, &v)) {
        snprintf(err, errlen, "stream lost");
        return -1;
    }
    stream_url(token, v.name, url, urllen);
    return 0;
}

void stream_adopt(const char *token) {
    pthread_mutex_lock(&g_lock);
    stream_t *s = find_locked(token);
    if (s) s->owned = 1;
    pthread_mutex_unlock(&g_lock);
    if (s) pthread_once(&g_monitor_once, start_monitor);
}

void stream_end(const char *token, int ins, const char *err) {
    pthread_mutex_lock(&g_lock);
    stream_t *s = find_locked(token);
    if (s && !s->stopping) {
        s->ins = ins;
        s->ins_finished_ms = plat_now_ms();
        snprintf(s->ins_err, sizeof s->ins_err, "%s", err);
        s->ra_quit = 1; // up to 1 GiB read ahead is of no use now; if the PS5 goes on after all, it starts again
        save_streams_locked();
    }
    pthread_mutex_unlock(&g_lock);
}

void stream_unowned(void) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_STREAMS; i++) {
        stream_t *s = &g_streams[i];
        if (!s->token[0] || s->owned || (s->ins != 3 && s->ins != 9)) continue;
        s->ins = 9; // up to 2.0.4 a 3 said that the PS5 had taken every byte, not that it was installed
        snprintf(s->ins_err, sizeof s->ins_err, "%s", UNCONFIRMED);
    }
    pthread_mutex_unlock(&g_lock);
}

// ---------- serving: what the read-ahead does not hold is fetched in parts, sent back in order ----------

#define PART_SIZE (2ll * 1024 * 1024) // from a service with a limit on requests: RA_CHUNK
#define PARTS_IN_FLIGHT MAX_CONNS     // and no more than the service's connections
#define PART_TRIES 8

static CURLSH *g_share;
static pthread_mutex_t g_share_locks[CURL_LOCK_DATA_LAST];
static pthread_once_t g_share_once = PTHREAD_ONCE_INIT;

static void share_lock(CURL *h, curl_lock_data data, curl_lock_access access, void *ud) {
    (void)h, (void)access, (void)ud;
    pthread_mutex_lock(&g_share_locks[data]);
}
static void share_unlock(CURL *h, curl_lock_data data, void *ud) {
    (void)h, (void)ud;
    pthread_mutex_unlock(&g_share_locks[data]);
}
static void share_init(void) {
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++) pthread_mutex_init(&g_share_locks[i], NULL);
    g_share = curl_share_init();
    if (!g_share) return;
    curl_share_setopt(g_share, CURLSHOPT_LOCKFUNC, share_lock);
    curl_share_setopt(g_share, CURLSHOPT_UNLOCKFUNC, share_unlock);
    curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
    curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
    curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
}

typedef struct {
    int64_t start, end; // inclusive
    char *buf;
    size_t got;
    int state; // 0 waiting to be (re)started, 1 fetching, 2 complete
    int tries;
    int64_t retry_at_ms;
    long code;
    int bad;
    int64_t size, total; // the whole file's, as it should be and as the server says it
    CURL *h;
} part;

static int64_t range_total(const char *p, size_t len) { // of a Content-Range header line; -1 for any other line
    const char *slash = len > 14 && !strncasecmp(p, "content-range:", 14) ? memchr(p, '/', len) : NULL;
    return slash ? strtoll(slash + 1, NULL, 10) : -1;
}

static size_t part_hdr(char *p, size_t sz, size_t n, void *ud) {
    part *pt = ud;
    size_t len = sz * n;
    if (len > 5 && !strncasecmp(p, "HTTP/", 5)) {
        const char *sp = memchr(p, ' ', len);
        pt->code = sp ? strtol(sp + 1, NULL, 10) : 0;
        pt->total = -1;
    }
    int64_t total = range_total(p, len);
    if (total >= 0) pt->total = total;
    return len;
}

static size_t part_body(char *p, size_t sz, size_t n, void *ud) {
    part *pt = ud;
    size_t len = sz * n;
    if (pt->code != 206 || pt->total != pt->size) { // only the asked bytes of this very file may reach the installer
        pt->bad = 1;
        return 0;
    }
    size_t room = (size_t)(pt->end - pt->start + 1) - pt->got;
    size_t take = len < room ? len : room;
    memcpy(pt->buf + pt->got, p, take);
    pt->got += take;
    return take < len ? 0 : len; // more than asked: stop there
}

static int part_start(CURLM *m, part *pt, const char *direct) {
    CURL *c = curl_easy_init();
    if (!c) return -1;
    char range[64];
    snprintf(range, sizeof range, "%lld-%lld", (long long)(pt->start + (int64_t)pt->got), (long long)pt->end);
    net_apply_dl(c, NULL);
    if (g_share && getenv("TORBOX_STREAM_SHARE")) curl_easy_setopt(c, CURLOPT_SHARE, g_share); // off: slowed the console down
    curl_easy_setopt(c, CURLOPT_URL, direct);
    net_doh_setup(c, direct);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_RANGE, range);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, part_hdr);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, pt);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, part_body);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, pt);
    curl_easy_setopt(c, CURLOPT_PRIVATE, pt);
    pt->code = 0, pt->bad = 0;
    if (curl_multi_add_handle(m, c) != CURLM_OK) {
        curl_easy_cleanup(c);
        return -1;
    }
    pt->h = c;
    pt->state = 1;
    return 0;
}

static void store_direct(const char *tok, const char *url) {
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_STREAMS; i++)
        if (!strcmp(g_streams[i].token, tok)) {
            free(g_streams[i].direct);
            g_streams[i].direct = strdup(url);
        }
    pthread_mutex_unlock(&g_lock);
}

// Another request of this stream may have found a new link since *url: 1 when it did, and *url is that one.
static int newer_direct(const char *tok, char **url) {
    char *newer = NULL;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_STREAMS; i++)
        if (!strcmp(g_streams[i].token, tok) && g_streams[i].direct && strcmp(g_streams[i].direct, *url)) newer = strdup(g_streams[i].direct);
    pthread_mutex_unlock(&g_lock);
    if (!newer) return 0;
    free(*url);
    *url = newer;
    return 1;
}

// *url's server does not answer or gives another file: the same file from another of TorBox's servers, for the whole stream.
static int next_server(const char *tok, char **url) {
    if (newer_direct(tok, url)) return 1;
    char *next = calloc(1, 4096), host[256];
    int found = next && tbs_elsewhere(*url, 1, next, 4096);
    if (found) {
        store_direct(tok, next);
        net_host_of(next, host, sizeof host);
        plat_log("stream %.8s: TorBox's server does not answer, going on from %s", tok, host);
        free(*url);
        *url = strdup(next);
    }
    free(next);
    return found;
}

typedef struct {
    const char *tok;
    int reqno; // 0: the read-ahead asks
} link_wait;

// Is a new link still of use to who asks for it?
static int link_wanted(void *ud) {
    const link_wait *w = ud;
    pthread_mutex_lock(&g_lock);
    const stream_t *s = find_locked(w->tok);
    const int on = s && !s->stopping && (w->reqno || !s->ra_quit);
    pthread_mutex_unlock(&g_lock);
    return on && !httpd_stopped();
}

// The link is new, so a server that does not know the file does not have it: another link would not help.
static int just_linked(const char *tok) {
    pthread_mutex_lock(&g_lock);
    const stream_t *s = find_locked(tok);
    const int yes = s && s->linked_ms && plat_now_ms() - s->linked_ms < JUST_LINKED_MS;
    pthread_mutex_unlock(&g_lock);
    return yes;
}

// A fresh direct link for the stream (after a refusal): updates the stream and the caller's copy. Not again right after the last
// one: when that did not help, the next would not either, and the service counts how often it is asked.
static void refresh_link(const char *tok, int reqno, const char *kind, const char *link, char **direct) {
    if (!strcmp(kind, "url")) return;
    pthread_mutex_lock(&g_lock);
    stream_t *s = find_locked(tok);
    const int64_t now = plat_now_ms();
    const int due = s && (!s->linked_ms || now - s->linked_ms >= NEW_LINK_MS);
    if (due) s->linked_ms = now;
    pthread_mutex_unlock(&g_lock);
    if (!due) return;
    char *fresh = malloc(4096), err[300] = "", name[256];
    if (!fresh) return;
    link_wait wait = {tok, reqno};
    inst_source src = {.link = (char *)link, .patient = 1, .keep_on = link_wanted, .ud = &wait};
    snprintf(src.kind, sizeof src.kind, "%s", kind);
    if (!resolve(&src, fresh, 4096, name, sizeof name, err, sizeof err)) {
        leave_failed_server(kind, fresh, 4096);
        free(*direct);
        *direct = strdup(fresh);
        store_direct(tok, fresh);
        plat_log("stream %.8s #%d: new direct link", tok, reqno);
    } else plat_log("stream %.8s #%d: new link failed: %s", tok, reqno, err);
    memset(fresh, 0, 4096);
    free(fresh);
}

// Sends bytes a..b of the stream to the installer. Returns the bytes sent; *why says how it ended.
static int64_t serve_range(int fd, stream_t *s, const char *tok, int reqno, const char *kind, const char *link,
                           char **direct, int64_t a, int64_t b, const char **why) {
    pthread_once(&g_share_once, share_init);
    CURLM *m = curl_multi_init();
    if (!m) {
        *why = "out of memory";
        return 0;
    }
    part ring[PARTS_IN_FLIGHT];
    memset(ring, 0, sizeof ring);
    const service *sv = service_of(kind, *direct);
    const int64_t psize = sv->name[0] ? RA_CHUNK : PART_SIZE;
    int64_t nparts = (b - a) / psize + 1, next_issue = 0, next_send = 0, sent = 0;
    int failed = 0, gone = 0;
    while (next_send < nparts && !failed && !gone) {
        int64_t now = plat_now_ms();
        pthread_mutex_lock(&g_lock);
        int stop = s->stopping;
        pthread_mutex_unlock(&g_lock);
        if (stop) {
            *why = "stopped";
            break;
        }
        // Queue new parts into free ring slots, and restart failed ones once their wait is over.
        while (next_issue < nparts && next_issue - next_send < sv->conns) {
            part *pt = &ring[next_issue % PARTS_IN_FLIGHT];
            if (!pt->buf) pt->buf = malloc((size_t)psize);
            if (!pt->buf) {
                failed = 1;
                *why = "out of memory";
                break;
            }
            pt->start = a + next_issue * psize;
            pt->end = pt->start + psize - 1 < b ? pt->start + psize - 1 : b;
            pt->size = s->size;
            pt->got = 0, pt->tries = 0, pt->state = 0, pt->retry_at_ms = 0;
            next_issue++;
        }
        for (int64_t k = next_send; k < next_issue && !failed; k++) {
            part *pt = &ring[k % PARTS_IN_FLIGHT];
            if (pt->state || now < pt->retry_at_ms) continue;
            pthread_mutex_lock(&g_lock);
            int go = request_go_locked(s, sv, 1);
            pthread_mutex_unlock(&g_lock);
            if (!go) break;
            if (part_start(m, pt, *direct)) {
                failed = 1;
                *why = "could not start a transfer";
            }
        }
        if (failed) break;
        int running = 0;
        curl_multi_perform(m, &running);
        CURLMsg *msg;
        int left;
        int refused = 0, elsewhere = 0;
        while ((msg = curl_multi_info_read(m, &left))) {
            if (msg->msg != CURLMSG_DONE) continue;
            part *pt = NULL;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, (char **)&pt);
            CURLcode rc = msg->data.result;
            net_doh_failed(msg->easy_handle, (int)rc);
            curl_multi_remove_handle(m, msg->easy_handle);
            curl_easy_cleanup(msg->easy_handle);
            if (!pt) continue;
            pt->h = NULL;
            if (pt->got == (size_t)(pt->end - pt->start + 1)) {
                pt->state = 2;
                continue;
            }
            // Dropped, stalled or refused: retry the rest of this part; a refusal gets a fresh link first.
            int another_file = pt->code == 206 && pt->bad;
            int refusal = (pt->bad && !another_file) || pt->code == 401 || pt->code == 403 || pt->code == 404 || pt->code == 410;
            refused |= refusal;
            elsewhere |= sv == &k_torbox && (another_file || server_silent(rc, (int64_t)pt->got) || (pt->code == 404 && just_linked(tok)));
            if (++pt->tries > PART_TRIES) {
                failed = 1;
                *why = "the file server kept failing";
                break;
            }
            plat_log("stream %.8s #%d: part at %lld: %s (HTTP %ld), retry %d", tok, reqno,
                     (long long)(pt->start + (int64_t)pt->got),
                     rc == CURLE_OK || rc == CURLE_WRITE_ERROR ? "stopped early" : curl_easy_strerror(rc), pt->code,
                     pt->tries);
            pt->state = 0;
            pt->retry_at_ms = plat_now_ms() + (pt->tries > 1 ? 1000 : 100);
        }
        if (elsewhere) refused = !next_server(tok, direct);
        if (refused && !newer_direct(tok, direct)) refresh_link(tok, reqno, kind, link, direct);
        // Send finished parts to the installer, in order.
        while (next_send < next_issue && ring[next_send % PARTS_IN_FLIGHT].state == 2) {
            part *pt = &ring[next_send % PARTS_IN_FLIGHT];
            if (http_send_raw(fd, pt->buf, pt->got)) {
                gone = 1;
                *why = "installer closed the connection";
                break;
            }
            sent += (int64_t)pt->got;
            pthread_mutex_lock(&g_lock); // counted as it goes, so progress and speed move smoothly
            if (!strcmp(s->token, tok)) s->served += (int64_t)pt->got, s->last_ms = plat_now_ms();
            pthread_mutex_unlock(&g_lock);
            pt->state = 0, pt->got = 0;
            next_send++;
        }
        if (next_send < nparts && !failed && !gone) curl_multi_poll(m, NULL, 0, 100, NULL);
    }
    for (int i = 0; i < PARTS_IN_FLIGHT; i++) {
        if (ring[i].h) {
            curl_multi_remove_handle(m, ring[i].h);
            curl_easy_cleanup(ring[i].h);
        }
        free(ring[i].buf);
    }
    curl_multi_cleanup(m);
    return sent;
}

// ---------- read-ahead: the installer reads front to back, so what lies ahead of it is fetched in advance ----------
//
// One thread per stream runs the service's connections (see service). Each asks for a run of RA_CHUNK chunks, the nearest to
// the installer that nobody has yet, and keeps its connection open for the next run. A chunk is served while it fills
// (`avail`), so the installer never waits for a whole one. Parts outside the window (the installer's first reads near the end
// of the file) and small reads go through serve_range.
#define RA_WIN 256 // chunks: up to 1 GiB ahead. The installer takes ~900 MB in a burst and then unpacks for ~5 s
#define RA_IDLE_MS 120000
#define RA_GIVE_UP_MS 300000 // a chunk that does not get one byte for this long

struct rablock {
    int64_t idx; // chunk number, -1 = unused
    char *buf;
    size_t len, got;
    size_t avail; // bytes the installer may read: `got` as of the last loop (published under g_lock)
    int state;    // 0 to fetch, 1 in a request, 2 ready, 3 given up
    int64_t stuck_ms; // since when nothing of it came, 0 = all is well
};

typedef struct {
    CURL *h;     // kept, and its connection with it
    char *url;   // what the request in flight went to
    int on;      // a request is in flight
    struct rablock *win;
    int64_t k, end, size; // the chunk that is filling, the last one of the request; the whole file's size
    int64_t came;         // bytes of this request so far
    int64_t total;        // the file's size as the server says it
    long code;
    int bad;
    int quick, streak; // failures in a row: quick tries first, then a growing wait
    net_sock_info si;  // its receive buffer
    int64_t retry_at_ms;
    int64_t began_ms, seen_ms, seen; // when it began; since when it is judged, and what had come by then
} raconn;

static size_t ra_hdr(char *p, size_t sz, size_t n, void *ud) {
    raconn *c = ud;
    size_t len = sz * n;
    if (len > 5 && !strncasecmp(p, "HTTP/", 5)) {
        const char *sp = memchr(p, ' ', len);
        c->code = sp ? strtol(sp + 1, NULL, 10) : 0;
        c->total = -1;
    }
    int64_t total = range_total(p, len);
    if (total >= 0) c->total = total;
    return len;
}

static size_t ra_body(char *p, size_t sz, size_t n, void *ud) {
    raconn *c = ud;
    size_t len = sz * n, done = 0;
    if (c->code != 206 || c->total != c->size) { // only the asked bytes of this very file may reach the installer
        c->bad = 1;
        return 0;
    }
    while (done < len && c->k <= c->end) {
        struct rablock *bl = &c->win[c->k % RA_WIN];
        size_t take = len - done < bl->len - bl->got ? len - done : bl->len - bl->got;
        memcpy(bl->buf + bl->got, p + done, take);
        bl->got += take, done += take;
        if (bl->got == bl->len) c->k++;
    }
    c->came += (int64_t)done;
    return done;
}

// The request is over or not wanted any more: what it did not fill is free for the next (g_lock held).
static void ra_release(raconn *c) {
    for (int64_t k = c->k; k <= c->end; k++) {
        struct rablock *bl = &c->win[k % RA_WIN];
        if (bl->idx == k && bl->state == 1) bl->state = 0;
    }
    c->on = 0;
}

// The next request: the nearest chunk nobody has, and as many after it as a request may ask for there. Near the installer
// requests are short, so that its bytes come first; further ahead they grow, because a long one keeps the line full.
// All connections together ask for no more than the window holds.
static int ra_claim(const struct rablock *win, const service *sv, int conns, int64_t base, int64_t nchunks, int64_t *from, int64_t *to) {
    int64_t end = base + RA_WIN < nchunks ? base + RA_WIN : nchunks, longest = RA_WIN / conns < sv->run ? RA_WIN / conns : sv->run;
    for (int64_t k = base; k < end; k++) {
        if (win[k % RA_WIN].state) continue;
        int64_t run = sv->run_min + (k - base) / conns;
        if (run > longest) run = longest;
        if (k - base >= RA_WIN / 2 && k + run > end && end < nchunks) return 0; // far ahead: only once a whole one fits
        *from = *to = k;
        while (*to + 1 < k + run && *to + 1 < end && !win[(*to + 1) % RA_WIN].state && !win[(*to + 1) % RA_WIN].got) ++*to;
        return 1;
    }
    return 0;
}

// Is this connection far slower than they usually are here? Judged over CRAWL_MS each time.
static int ra_crawls(raconn *c, double usual, int64_t now) {
    if (now - c->seen_ms < CRAWL_MS) return 0;
    const double rate = (double)(c->came - c->seen) / (double)(now - c->seen_ms);
    c->seen_ms = now, c->seen = c->came;
    return rate * 4 < usual;
}

static int64_t lowest_pos(const stream_t *s) { // of the installer's open requests, -1 = none (g_lock held)
    int64_t lo = -1;
    for (int i = 0; i < 4; i++)
        if (s->pos[i] >= 0 && (lo < 0 || s->pos[i] < lo)) lo = s->pos[i];
    return lo;
}

static int ra_begin(CURLM *m, raconn *c, const char *direct) {
    if (!c->h && !(c->h = curl_easy_init())) return -1;
    struct rablock *bl = &c->win[c->k % RA_WIN], *last = &c->win[c->end % RA_WIN];
    char range[64];
    snprintf(range, sizeof range, "%lld-%lld", (long long)(c->k * RA_CHUNK + (int64_t)bl->got),
             (long long)(c->end * RA_CHUNK + (int64_t)last->len - 1));
    free(c->url);
    c->url = strdup(direct);
    c->code = 0, c->bad = 0, c->came = 0, c->total = -1;
    c->began_ms = c->seen_ms = plat_now_ms(), c->seen = 0;
    net_apply_dl(c->h, &c->si);
    curl_easy_setopt(c->h, CURLOPT_URL, direct);
    net_doh_setup(c->h, direct);
    curl_easy_setopt(c->h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c->h, CURLOPT_RANGE, range);
    curl_easy_setopt(c->h, CURLOPT_CONNECTTIMEOUT, NO_ANSWER_S);
    curl_easy_setopt(c->h, CURLOPT_LOW_SPEED_LIMIT, 1L); // not one byte for this long
    curl_easy_setopt(c->h, CURLOPT_LOW_SPEED_TIME, NO_ANSWER_S);
    curl_easy_setopt(c->h, CURLOPT_HEADERFUNCTION, ra_hdr);
    curl_easy_setopt(c->h, CURLOPT_HEADERDATA, c);
    curl_easy_setopt(c->h, CURLOPT_WRITEFUNCTION, ra_body);
    curl_easy_setopt(c->h, CURLOPT_WRITEDATA, c);
    curl_easy_setopt(c->h, CURLOPT_PRIVATE, c);
    return curl_multi_add_handle(m, c->h) == CURLM_OK ? 0 : -1;
}

// What the speed came from, for the log: a thread that waits is held up by the server or the installer, one that works without
// a processor by whatever else runs on the console.
typedef struct {
    int64_t at_us, waited_us;
    plat_use use;
} ra_tally;

static ra_tally ra_tally_now(int64_t waited_us) {
    ra_tally t = {plat_now_us(), waited_us, {0, 0, 0}};
    plat_thread_use(&t.use);
    return t;
}

static void ra_cost(const ra_tally *from, const ra_tally *to, const raconn *conn, const char *host, char *out, size_t len) {
    int64_t all = to->at_us - from->at_us, worked = all - (to->waited_us - from->waited_us), cpu = to->use.cpu_us - from->use.cpu_us;
    int buffer = 0, before = 0;
    for (int i = 0; i < MAX_CONNS; i++)
        if (conn[i].si.after) buffer = conn[i].si.after, before = conn[i].si.before;
    if (all < 1) all = 1;
    if (worked < 0) worked = 0;
    if (worked > all) worked = all;
    if (cpu < 0) cpu = 0;
    if (cpu > all) cpu = all;
    snprintf(out, len, "from %s, receive buffer %d KiB (%d before); the thread: working %d%%, on a processor %d%%, pushed off %lld times, "
             "%lld page faults; app %s", host[0] ? host : "nowhere", buffer / 1024, before / 1024, (int)(worked * 100 / all),
             (int)(cpu * 100 / all), (long long)(to->use.pushed - from->use.pushed), (long long)(to->use.faults - from->use.faults),
             title_running() ? "open" : "closed");
}

// Finds the number of connections that is fastest here, up to the most that service was measured to take. A server that leaves
// some of them without an answer gets fewer. After that it is asked with more now and then, which stay only if that is clearly
// faster.
#define TUNE_MS 10000 // a round: this long to measure, half of it before that for the new connections to get going
#define TUNE_BEHIND 64 // chunks ready in a row: so far ahead, the installer is what everything waits for
typedef struct {
    int conns, most;
    int before;       // while trying more: what it was, else 0
    int misses;       // tries that brought nothing, in a row: each one makes the next wait longer
    int round_ms;
    double rate;      // MB/s with `before`
    int64_t from_ms, from_bytes, settle_ms, hold_ms, shrunk_ms;
} tuner;

static void tune_again(tuner *t, int64_t now) { // the next round, with other connections
    t->settle_ms = now + t->round_ms / 2;
}

static void tune_hold(tuner *t, int64_t now) {
    t->hold_ms = now + ((int64_t)t->round_ms * 12 << (t->misses < 4 ? t->misses : 4)); // 2, 4, 8 ... 32 minutes
    t->misses++;
}

// Called all the time. fetched: bytes so far; network: the server and the way to it alone say how fast it goes.
static void tune(tuner *t, const char *tok, int64_t now, int64_t fetched, int network) {
    if (now < t->settle_ms || !network) {
        t->from_ms = now, t->from_bytes = fetched;
        return;
    }
    if (now - t->from_ms < t->round_ms) return;
    double rate = (double)(fetched - t->from_bytes) / 1e3 / (double)(now - t->from_ms);
    t->from_ms = now, t->from_bytes = fetched;
    if (t->before) {
        int found = rate > t->rate * 1.15;
        plat_log("stream %.8s: connections %d -> %d: %.1f -> %.1f MB/s, %s", tok, t->before, t->conns, t->rate, rate, found ? "faster" : "no faster");
        if (!found) t->conns = t->before, tune_hold(t, now), tune_again(t, now);
        else t->misses = 0;
        t->before = 0;
    }
    if (t->conns < t->most && now >= t->hold_ms) {
        t->before = t->conns, t->rate = rate;
        t->conns += t->conns / 2 > 1 ? t->conns / 2 : 1;
        if (t->conns > t->most) t->conns = t->most;
        tune_again(t, now);
    }
}

// The server does not take that many connections.
static void tune_fewer(tuner *t, const char *tok, int64_t now) {
    if (now - t->shrunk_ms < 2000 || t->conns < 3) return; // those of the same moment count once
    int was = t->conns;
    t->conns = t->before ? t->before : t->conns * 3 / 4;
    t->before = 0, t->shrunk_ms = now;
    if (t->misses < 2) t->misses = 2;
    tune_hold(t, now), tune_again(t, now);
    plat_log("stream %.8s: connections %d -> %d: the server does not take more", tok, was, t->conns);
}

static void *ra_thread(void *arg) {
    stream_t *s = arg;
    char tok[33], kind[12], host[256] = "", cost[512];
    raconn conn[MAX_CONNS];
    memset(conn, 0, sizeof conn);
    pthread_mutex_lock(&g_lock);
    snprintf(tok, sizeof tok, "%s", s->token);
    snprintf(kind, sizeof kind, "%s", s->kind);
    char *link = strdup(s->link);
    struct rablock *win = s->win; // made by serve_window
    int64_t size = s->size, nchunks = (size + RA_CHUNK - 1) / RA_CHUNK;
    service *sv = service_of(kind, s->direct);
    tuner t = {.conns = sv->conns, .most = sv->most, .round_ms = TUNE_MS};
    pthread_mutex_unlock(&g_lock);
#ifndef __PROSPERO__
    const char *env = getenv("DEBRID_TUNE_MS"); // host tests
    if (env && atoi(env) > 0) t.round_ms = atoi(env);
#endif
    for (int i = 0; i < MAX_CONNS; i++) conn[i].win = win, conn[i].size = size;
    CURLM *m = curl_multi_init();
    double usual = 0; // what one connection brings, KB/s
    int64_t idle_since = plat_now_ms(), report_ms = idle_since, fetched = 0, fetched_at_report = 0, waited_us = 0, moved_ms = 0;
    tune_again(&t, idle_since);
    const ra_tally began = ra_tally_now(0);
    ra_tally reported = began;
    plat_log("stream %.8s: read-ahead started, %d connections%s%s", tok, t.conns, sv->name[0] ? " to " : "", sv->name);
    while (win && m && link) {
        int64_t now = plat_now_ms();
        pthread_mutex_lock(&g_lock);
        if (strcmp(s->token, tok) || s->ra_quit) {
            pthread_mutex_unlock(&g_lock);
            break;
        }
        if (s->active) idle_since = now;
        else if (now - idle_since > RA_IDLE_MS) {
            pthread_mutex_unlock(&g_lock);
            break;
        }
        // Slide the window to [base, base + RA_WIN): a request outside it (the installer jumped) is not wanted any more, and
        // the places of chunks the installer has passed are used again.
        int64_t base = s->base, end = base + RA_WIN < nchunks ? base + RA_WIN : nchunks;
        for (int i = 0; i < MAX_CONNS; i++)
            if (conn[i].on && (conn[i].k < base || conn[i].end >= end)) {
                curl_multi_remove_handle(m, conn[i].h);
                ra_release(&conn[i]);
            }
        for (int64_t k = base; k < end; k++) {
            struct rablock *bl = &win[k % RA_WIN];
            if (bl->idx == k) continue;
            bl->idx = k, bl->state = 0, bl->got = 0, bl->avail = 0, bl->stuck_ms = 0;
            bl->len = (size_t)(k * RA_CHUNK + RA_CHUNK <= size ? RA_CHUNK : size - k * RA_CHUNK);
        }
        int moved = 0, in_flight = 0, waiting = 0; // waiting: after a failure, and nobody asks in their place
        int64_t ready = 0, lo = lowest_pos(s);
        for (int i = 0; i < RA_WIN; i++) {
            struct rablock *bl = &win[i];
            if (bl->avail != bl->got) {
                fetched += (int64_t)(bl->got - bl->avail), s->ra_fetched += (int64_t)(bl->got - bl->avail);
                bl->avail = bl->got, bl->stuck_ms = 0, moved = 1;
            }
            if (bl->idx >= 0 && bl->got == bl->len) bl->state = 2;
            if (bl->idx >= base) ready += (int64_t)bl->avail;
        }
        if (moved) pthread_cond_broadcast(&s->cv), moved_ms = now;
        if (lo >= base * RA_CHUNK) ready -= lo - base * RA_CHUNK;
        s->ahead = ready > 0 ? ready : 0;
        for (int i = 0; i < MAX_CONNS; i++) in_flight += conn[i].on, waiting += now < conn[i].retry_at_ms;
        int64_t in_a_row = 0, left_to_ask = 0;
        while (base + in_a_row < end && win[(base + in_a_row) % RA_WIN].state == 2) in_a_row++;
        for (int64_t k = base; k < end; k++) left_to_ask += !win[k % RA_WIN].state;
        // The installer reads in order: a connection that crawls with what it needs next holds up all that is ready behind it.
        const int others_wait = s->ahead >= CRAWL_BEHIND || (end == nchunks && !left_to_ask); // (at the file's end there is little behind it)
        for (int i = 0; i < MAX_CONNS; i++) {
            raconn *c = &conn[i];
            if (!c->on || !ra_crawls(c, usual, now) || c->k != base + in_a_row || !others_wait) continue;
            plat_log("stream %.8s: read-ahead at %lld: the connection came to a crawl, asking again for what it held", tok, (long long)(c->k * RA_CHUNK));
            curl_multi_remove_handle(m, c->h); // closes it
            ra_release(c);
            in_flight--;
        }
        tune(&t, tok, now, fetched, now - moved_ms < t.round_ms / 4 && in_a_row < TUNE_BEHIND && (end < nchunks || left_to_ask));
        if (!t.before) sv->conns = t.conns; // the next install starts with it
        if (now - report_ms >= 10000) { // what limits the speed: few MB ahead = the network, many = the installer
            const ra_tally upto = ra_tally_now(waited_us);
            ra_cost(&reported, &upto, conn, host, cost, sizeof cost);
            plat_log("stream %.8s: read-ahead %d/%d connections, %lld MB ready ahead, fetching %.1f MB/s %s", tok, in_flight, t.conns,
                     (long long)(s->ahead / 1000000), (fetched - fetched_at_report) / 1e3 / (double)(now - report_ms), cost);
            report_ms = now, fetched_at_report = fetched, reported = upto;
        }
        for (int i = 0; i < MAX_CONNS && in_flight + waiting < t.conns && s->direct; i++) {
            raconn *c = &conn[i];
            if (c->on || now < c->retry_at_ms || !ra_claim(win, sv, t.conns, base, nchunks, &c->k, &c->end)) continue;
            int64_t k = c->k;
            while (k <= c->end && (win[k % RA_WIN].buf || (win[k % RA_WIN].buf = malloc(RA_CHUNK)))) k++;
            c->end = k - 1; // no more than there is memory for
            if (c->end < c->k || !request_go_locked(s, sv, c->k <= base + 1)) break;
            if (ra_begin(m, c, s->direct)) break;
            net_host_of(s->direct, host, sizeof host);
            for (k = c->k; k <= c->end; k++) win[k % RA_WIN].state = 1;
            c->on = 1, in_flight++;
        }
        s->conns = t.conns, s->conns_busy = in_flight;
        s->ps5_slower = 2 * in_flight <= t.conns && (s->ahead >= TUNE_BEHIND * RA_CHUNK || (end == nchunks && !left_to_ask));
        pthread_mutex_unlock(&g_lock);

        int running = 0, refused = 0, elsewhere = 0;
        char *failed_url = NULL;
        curl_multi_perform(m, &running);
        CURLMsg *msg;
        int left;
        while ((msg = curl_multi_info_read(m, &left))) {
            if (msg->msg != CURLMSG_DONE) continue;
            raconn *c = NULL;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, (char **)&c);
            CURLcode rc = msg->data.result;
            net_doh_failed(msg->easy_handle, (int)rc);
            curl_multi_remove_handle(m, msg->easy_handle); // the connection stays with m, for the next request
            if (!c) continue;
            if (c->k > c->end) { // all of it came
                const int64_t took = plat_now_ms() - c->began_ms;
                const double rate = (double)c->came / (double)(took > 0 ? took : 1);
                usual = usual > 0 ? usual * .9 + rate * .1 : rate;
                c->on = 0, c->quick = c->streak = 0, c->retry_at_ms = 0;
                continue;
            }
            int another_file = c->code == 206 && c->total != c->size;
            int busy = c->code == 429 || c->code == 503;
            int refusal = c->code == 401 || c->code == 403 || c->code == 404 || c->code == 410 || (c->bad && !another_file && !busy);
            int64_t at = plat_now_ms(), wait = 200;
            if (c->came) c->quick = c->streak = 0; // it moved: a dropped connection
            else if (c->streak || ++c->quick >= 3) wait = ++c->streak < 5 ? c->streak * 1000 : 5000;
            c->retry_at_ms = at + wait;
            // No answer while the others get theirs: one connection too many. (Without any, the server or the network is gone.)
            int trying = t.before || at - t.shrunk_ms < NO_ANSWER_S * 1000, unanswered = server_silent(rc, c->came) && at - moved_ms < 1000;
            if (busy || (unanswered && (trying || sv != &k_torbox))) tune_fewer(&t, tok, at);
            else trying = 0;
            if (sv == &k_torbox && ((!trying && (server_silent(rc, c->came) || another_file)) || (c->code == 404 && just_linked(tok)))) elsewhere = 1;
            if (refusal) refused = 1;
            if ((elsewhere || refused) && !failed_url && c->url) failed_url = strdup(c->url);
            pthread_mutex_lock(&g_lock);
            struct rablock *bl = &win[c->k % RA_WIN];
            if (!bl->stuck_ms) bl->stuck_ms = at;
            int given_up = at - bl->stuck_ms > RA_GIVE_UP_MS;
            if (given_up) bl->state = 3;
            if (c->streak <= 1 || given_up)
                plat_log("stream %.8s: read-ahead at %lld: %s (HTTP %ld), %s", tok, (long long)(c->k * RA_CHUNK + (int64_t)bl->got),
                         another_file ? "another file" : rc == CURLE_OK || rc == CURLE_WRITE_ERROR ? "stopped early" : curl_easy_strerror(rc),
                         c->code, given_up ? "given up" : "retrying");
            ra_release(c);
            pthread_cond_broadcast(&s->cv);
            pthread_mutex_unlock(&g_lock);
        }
        if (failed_url && elsewhere) refused = !next_server(tok, &failed_url); // (no other server left: what TorBox says now)
        if (failed_url && refused && !newer_direct(tok, &failed_url)) refresh_link(tok, 0, kind, link, &failed_url);
        if (failed_url) memset(failed_url, 0, strlen(failed_url)), free(failed_url);
        const int64_t waits_from = plat_now_us();
        curl_multi_poll(m, NULL, 0, 50, NULL);
        waited_us += plat_now_us() - waits_from;
    }
    const ra_tally ended = ra_tally_now(waited_us);
    ra_cost(&began, &ended, conn, host, cost, sizeof cost);
    for (int i = 0; i < MAX_CONNS; i++) {
        if (conn[i].on && m) curl_multi_remove_handle(m, conn[i].h);
        if (conn[i].h) curl_easy_cleanup(conn[i].h);
        if (conn[i].url) memset(conn[i].url, 0, strlen(conn[i].url)), free(conn[i].url);
    }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; win && i < RA_WIN; i++) {
        free(win[i].buf);
        win[i].buf = NULL, win[i].idx = -1, win[i].state = 0;
    }
    if (!strcmp(s->token, tok)) {
        free(s->win);
        s->win = NULL;
        s->ra_running = 0;
        s->conns = s->conns_busy = s->ps5_slower = 0;
        pthread_cond_broadcast(&s->cv);
    }
    pthread_mutex_unlock(&g_lock);
    if (m) curl_multi_cleanup(m);
    free(link);
    plat_log("stream %.8s: read-ahead stopped (%lld MB fetched %s)", tok, (long long)(fetched / 1000000), cost);
    return NULL;
}

// The window follows the lowest position any open installer request is reading (g_lock held).
static void ra_update_base(stream_t *s) {
    int64_t lo = lowest_pos(s);
    if (lo >= 0) s->base = lo / RA_CHUNK;
}

// Sends a..b from the read-ahead window. Returns bytes sent; *next is where it stopped (b + 1 when all sent; less
// when the rest lies outside the window or a block failed, for serve_range to finish); *gone if the installer left.
static int64_t serve_window(int fd, stream_t *s, const char *tok, int64_t a, int64_t b, int64_t *next, int *gone) {
    *next = a, *gone = 0;
    char *tmp = malloc(RA_CHUNK);
    if (!tmp) return 0;
    pthread_mutex_lock(&g_lock);
    int me = -1;
    for (int i = 0; i < 4 && me < 0; i++)
        if (s->pos[i] < 0) me = i;
    if (me < 0 || strcmp(s->token, tok)) {
        pthread_mutex_unlock(&g_lock);
        free(tmp);
        return 0;
    }
    s->pos[me] = a;
    ra_update_base(s);
    if (!s->ra_running && !s->stopping && (s->win = calloc(RA_WIN, sizeof *s->win))) { // here, so that this very request waits for it already
        s->ra_quit = 0;
        for (int i = 0; i < RA_WIN; i++) s->win[i].idx = -1;
        s->ra_running = 1;
        if (plat_start_thread(ra_thread, s)) free(s->win), s->win = NULL, s->ra_running = 0;
    }
    int64_t off = a, sent = 0;
    while (off <= b && s->ra_running && !s->stopping) {
        int64_t k = off / RA_CHUNK;
        s->pos[me] = off;
        ra_update_base(s);
        if (k >= s->base + RA_WIN) break; // outside the window: another request holds it further back
        struct rablock *bl = s->win ? &s->win[k % RA_WIN] : NULL;
        int64_t waited = plat_now_ms();
        int64_t need = off - k * RA_CHUNK; // offset inside the block
        while (s->ra_running && s->win &&
               !(bl->idx == k && (bl->state == 2 || bl->state == 3 || (int64_t)bl->avail > need)) &&
               plat_now_ms() - waited < 300000) {
            struct timeval tv;
            gettimeofday(&tv, NULL);
            struct timespec ts = {tv.tv_sec, (tv.tv_usec + 200000L) * 1000L};
            if (ts.tv_nsec >= 1000000000L) ts.tv_sec++, ts.tv_nsec -= 1000000000L;
            pthread_cond_timedwait(&s->cv, &g_lock, &ts);
            bl = s->win ? &s->win[k % RA_WIN] : NULL;
            if (!bl) break;
        }
        if (!bl || bl->idx != k || (int64_t)bl->avail <= need) break; // failed or timed out: serve_range takes over
        int64_t from = need, to = b - k * RA_CHUNK < (int64_t)bl->avail - 1 ? b - k * RA_CHUNK : (int64_t)bl->avail - 1;
        size_t n = (size_t)(to - from + 1);
        memcpy(tmp, bl->buf + from, n);
        pthread_mutex_unlock(&g_lock);
        int fail = http_send_raw(fd, tmp, n);
        pthread_mutex_lock(&g_lock);
        if (fail) {
            *gone = 1;
            break;
        }
        off += (int64_t)n, sent += (int64_t)n;
        if (!strcmp(s->token, tok)) s->served += (int64_t)n, s->last_ms = plat_now_ms();
    }
    s->pos[me] = -1; // the window stays where it is for the installer's next request
    pthread_mutex_unlock(&g_lock);
    free(tmp);
    *next = off;
    return sent;
}

// Sends bytes a..b of a package file on this console to the installer. Sets *why when it stops short.
static int64_t serve_local(int fd, stream_t *s, const char *tok, const char *path, int64_t a, int64_t b,
                           const char **why) {
    int f = open(path, O_RDONLY | O_NOFOLLOW);
    if (f < 0) {
        *why = "file missing";
        return 0;
    }
    char *buf = malloc(1 << 20);
    int64_t sent = 0;
    while (buf && a + sent <= b) {
        size_t want = (size_t)(b - a - sent + 1 < (1 << 20) ? b - a - sent + 1 : (1 << 20));
        ssize_t n = pread(f, buf, want, (off_t)(a + sent));
        if (n <= 0) {
            *why = "file ended early";
            break;
        }
        if (http_send_raw(fd, buf, (size_t)n)) {
            *why = "installer closed the connection";
            break;
        }
        sent += n;
        pthread_mutex_lock(&g_lock);
        if (!strcmp(s->token, tok)) s->served += n, s->last_ms = plat_now_ms();
        int stopping = !strcmp(s->token, tok) && s->stopping;
        pthread_mutex_unlock(&g_lock);
        if (stopping) {
            *why = "stopped";
            break;
        }
    }
    free(buf);
    close(f);
    return sent;
}

// Which bytes of size are asked for: 1 for a part, 0 for all of them.
static int asked_range(const char *range, int64_t size, int64_t *a, int64_t *b) {
    long long x = -1, y = -1;
    int partial = 0;
    *a = 0, *b = size - 1;
    if (sscanf(range, "bytes=%lld-%lld", &x, &y) >= 1 && x >= 0) {
        *a = x;
        if (y >= 0) *b = y;
        partial = 1;
    } else if (sscanf(range, "bytes=-%lld", &y) == 1 && y > 0) {
        *a = size > y ? size - y : 0;
        partial = 1;
    }
    if (*b >= size) *b = size - 1;
    return partial;
}

// The head of an answer with bytes a..b of size. NULL when it was sent, or why there is nothing more to send.
static const char *send_head(int fd, int partial, int64_t a, int64_t b, int64_t size) {
    char head[512];
    if (a > b || a >= size) {
        snprintf(head, sizeof head, "Content-Range: bytes */%lld\r\n", (long long)size);
        http_send(fd, 416, "text/plain", "", 0, head);
        return "range not satisfiable";
    }
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %d %s\r\nContent-Type: application/octet-stream\r\nContent-Length: %lld\r\n"
                     "Accept-Ranges: bytes\r\nConnection: close\r\n",
                     partial ? 206 : 200, partial ? "Partial Content" : "OK", (long long)(b - a + 1));
    if (partial) n += snprintf(head + n, sizeof head - n, "Content-Range: bytes %lld-%lld/%lld\r\n", (long long)a,
                               (long long)b, (long long)size);
    n += snprintf(head + n, sizeof head - n, "\r\n");
    return http_send_raw(fd, head, (size_t)n) ? "installer gone" : NULL;
}

// The console asks for <content id>.crc beside the package when it did not get the table of checksums from the package's end
// (pkgend.c). Only that table will do: it refuses the package for anything else, and a 404 says that there is none.
static int is_sums_name(const char *name, const char *package) {
    const size_t n = strlen(name), m = strlen(package);
    return n > 4 && !strcasecmp(name + n - 4, ".crc") && !(m > 4 && !strcasecmp(package + m - 4, ".crc"));
}

static void serve_sums(http_req *r, const char *tok, const char *name, const inst_source *src, const char *direct, int64_t size) {
    unsigned char *table = NULL;
    size_t len = 0;
    int64_t a, b;
    const int rc = instcheck_sums(src, direct, size, &table, &len);
    const char *why = NULL;
    if (rc < 0) http_send(r->fd, 502, "text/plain", "not read", 8, NULL), why = "they could not be read";
    else if (!rc) http_send(r->fd, 404, "text/plain", "not found", 9, NULL), why = "there are none in this package";
    else {
        const int partial = asked_range(r->range, (int64_t)len, &a, &b);
        why = send_head(r->fd, partial, a, b, (int64_t)len);
        if (!why && strcmp(r->method, "HEAD") && http_send_raw(r->fd, table + a, (size_t)(b - a + 1))) why = "installer closed the connection";
    }
    free(table);
    char sent[40] = "";
    if (!why) snprintf(sent, sizeof sent, "%lld bytes", (long long)(b - a + 1));
    plat_log("stream %.8s: checksums asked for, %.80s (%s): %s", tok, name, r->range[0] ? r->range : "whole file", why ? why : sent);
}

void stream_handle(http_req *r) {
    const char *p = r->path + 8;
    if (strcspn(p, "/") != 32) {
        http_send(r->fd, 404, "text/plain", "not found", 9, NULL);
        return;
    }
    char tok[33], kind[12];
    memcpy(tok, p, 32);
    tok[32] = 0;
    pthread_mutex_lock(&g_lock);
    stream_t *s = NULL;
    for (int i = 0; i < MAX_STREAMS; i++)
        if (!strcmp(g_streams[i].token, tok)) s = &g_streams[i];
    if (!s || s->stopping) {
        pthread_mutex_unlock(&g_lock);
        http_send(r->fd, 404, "text/plain", "not found", 9, NULL);
        return;
    }
    char asked[256]; // the file's name in the address: the console can ask for others beside the package
    snprintf(asked, sizeof asked, "%s", p[32] ? p + 33 : "");
    url_decode(asked);
    sanitize_name(asked); // as the stream's own name is
    if (is_sums_name(asked, s->name)) { // another file: it says nothing about how far the install is
        inst_source src = {.link = strdup(s->link), .local = !strcmp(s->kind, "file")};
        snprintf(src.kind, sizeof src.kind, "%s", s->kind);
        char *now = s->direct ? strdup(s->direct) : NULL;
        const int64_t whole = s->size;
        s->active++;
        pthread_mutex_unlock(&g_lock);
        serve_sums(r, tok, asked, &src, now, whole);
        if (now) memset(now, 0, strlen(now)), free(now);
        free(src.link);
        pthread_mutex_lock(&g_lock);
        if (!strcmp(s->token, tok)) s->active--, s->last_ms = plat_now_ms();
        pthread_mutex_unlock(&g_lock);
        return;
    }
    const int other = asked[0] && strcmp(asked, s->name);
    if (s->ins == 5 || (s->ins == 4 && s->owned)) { // the PS5 pulls again after a pause we took for its end
        s->ins = 2;
        s->outcome = STREAM_GOES_ON;
        s->ins_err[0] = 0;
        s->ins_finished_ms = 0;
        s->gone_ms = 0;
        plat_log("install %.8s: the PS5 resumed", tok);
    }
    s->active++;
    int reqno = ++s->requests;
    int64_t size = s->size;
    if (s->restored && r->range[0]) { // after a restart: the installer's first big read is where it really is
        long long ra = -1, rb = -1;
        if (sscanf(r->range, "bytes=%lld-%lld", &ra, &rb) == 2 && rb - ra + 1 >= (1 << 20)) {
            if (ra > s->served && ra < size - 256ll * 1024 * 1024) {
                plat_log("install %.8s: progress picked up at %lld (was %lld)", tok, ra, (long long)s->served);
                s->served = s->saved_served = ra;
                s->sp_n = 0; // that jump is not speed: measure afresh
            }
            s->restored = 0;
        }
    }
    snprintf(kind, sizeof kind, "%s", s->kind);
    char *link = strdup(s->link), *direct = s->direct ? strdup(s->direct) : NULL;
    pthread_mutex_unlock(&g_lock);
    if (!direct && strcmp(kind, "file")) { // restored after a restart: get a direct link first
        refresh_link(tok, reqno, kind, link, &direct);
        if (!direct && !strcmp(kind, "url")) direct = strdup(link);
        if (direct && !strcmp(kind, "url")) {
            pthread_mutex_lock(&g_lock);
            if (!s->direct) s->direct = strdup(direct);
            pthread_mutex_unlock(&g_lock);
        }
        if (!direct) {
            http_send(r->fd, 502, "text/plain", "no link", 7, NULL);
            pthread_mutex_lock(&g_lock);
            s->active--;
            pthread_mutex_unlock(&g_lock);
            free(link);
            return;
        }
    }

    int64_t a, b;
    const int partial = asked_range(r->range, size, &a, &b);
    int verbose = reqno <= 40 || reqno % 100 == 0; // the installer sends hundreds of requests
    if (verbose) {
        struct sockaddr_in peer;
        socklen_t pl = sizeof peer;
        char ip[64] = "?";
        if (!getpeername(r->fd, (struct sockaddr *)&peer, &pl)) inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
        plat_log("stream %.8s #%d: %s %s from %s%s%.80s", tok, reqno, r->method, r->range[0] ? r->range : "(whole file)", ip,
                 other ? ", for " : "", other ? asked : "");
    }

    int64_t sent = 0, t0 = plat_now_ms();
    const char *why = "done", *no = send_head(r->fd, partial, a, b, size);
    if (no) why = no;
    else if (strcmp(r->method, "HEAD")) {
        int64_t next = a;
        int gone = 0;
        if (!strcmp(kind, "file")) {
            sent = serve_local(r->fd, s, tok, link, a, b, &why);
            next = b + 1;
        } else if (b - a + 1 >= (1 << 20)) sent = serve_window(r->fd, s, tok, a, b, &next, &gone); // large reads
        pthread_mutex_lock(&g_lock);
        int stopping = s->stopping;
        pthread_mutex_unlock(&g_lock);
        if (gone) why = "installer closed the connection";
        else if (stopping) why = "stopped";
        else if (next <= b) sent += serve_range(r->fd, s, tok, reqno, kind, link, &direct, next, b, &why);
    }
    int64_t ms = plat_now_ms() - t0;
    if (verbose || strcmp(why, "done"))
        plat_log("stream %.8s #%d: %s, %lld bytes in %.1f s (%.1f MB/s)", tok, reqno, why, (long long)sent,
                 ms / 1000.0, ms > 0 ? sent / 1e3 / ms : 0.0);
    if (direct) memset(direct, 0, strlen(direct)), free(direct);
    free(link);
    pthread_mutex_lock(&g_lock);
    if (!strcmp(s->token, tok)) {
        s->active--;
        s->last_ms = plat_now_ms();
        if (!strcmp(why, "installer closed the connection") && a + sent <= b) s->gone_ms = s->last_ms;
        if (sent > 0 && a + sent > b && b == size - 1 && s->served >= size * 9 / 10) s->end_seen = 1;
    }
    pthread_mutex_unlock(&g_lock);
}

// ---------- how an install goes, as far as the pulling shows ----------

// Measures the speeds, and says what the console's reading means: the whole package was pulled, it stopped, or it hung up. The
// queue decides what comes of it; an install the queue does not know (started by an earlier version) ends here.
static void *monitor_thread(void *arg) {
    (void)arg;
    int64_t quiet_done = 8000, quiet_stall = 180000; // after the last request: delivered / stopped
    int64_t quiet_cancel = 15000; // after the installer closed a connection mid-transfer: cancelled on the PS5
    int64_t save_every = 5000;    // how often progress is saved for restarts
#ifndef __PROSPERO__
    const char *env = getenv("TORBOX_INSTALL_QUIET_MS"); // host tests
    if (env && atoi(env) > 0) quiet_done = atoi(env);
    env = getenv("TORBOX_INSTALL_STALL_MS");
    if (env && atoi(env) > 0) quiet_stall = atoi(env);
    env = getenv("TORBOX_INSTALL_CANCEL_MS");
    if (env && atoi(env) > 0) quiet_cancel = atoi(env);
    env = getenv("TORBOX_INSTALL_SAVE_MS");
    if (env && atoi(env) > 0) save_every = atoi(env);
#endif
    for (;;) {
        plat_sleep_ms(quiet_done < 3000 ? 500 : 1000);
        const int64_t away = plat_away_ms(); // rest mode or no network: the PS5 could not pull, so it was not quiet
        pthread_mutex_lock(&g_lock);
        int64_t now = plat_now_ms();
        for (int i = 0; i < MAX_STREAMS; i++) {
            stream_t *s = &g_streams[i];
            int last = s->sp_n ? (s->sp_n - 1) % SP_RING : -1;
            if (s->token[0] && (last < 0 || now - s->sp_ms[last] >= 900)) { // one sample a second
                int k = s->sp_n % SP_RING, oldest = s->sp_n >= SP_RING ? (s->sp_n + 1) % SP_RING : 0;
                s->sp_ms[k] = now, s->sp_served[k] = s->served, s->sp_fetched[k] = s->ra_fetched;
                s->sp_ps5[k] = (char)s->ps5_slower;
                s->sp_n++;
                if (s->sp_n >= 2) {
                    double dt = (double)(now - s->sp_ms[oldest]) / 1000.0;
                    s->speed = dt > 0 ? (double)(s->served - s->sp_served[oldest]) / dt : 0;
                    s->net_speed = dt > 0 ? (double)(s->ra_fetched - s->sp_fetched[oldest]) / dt : 0;
                    if (s->speed < 0) s->speed = 0;
                    if (s->net_speed < 0) s->net_speed = 0;
                }
            }
            if (s->stopping) { // Stop pressed: remove it once nothing uses it any more
                s->ra_quit = 1;
                if (!s->active && !s->ra_running) {
                    plat_log("install %.8s: stopped and removed", s->token);
                    clear_slot_locked(s);
                    save_streams_locked();
                }
                continue;
            }
            if (s->ins != 2) continue;
            s->ins_done = s->served;
            s->ins_total = s->size;
            if (s->active) s->ins_report_ms = now; // the PS5 is pulling: that is its news
            else if (s->last_ms > s->ins_report_ms) s->ins_report_ms = s->last_ms;
            // The installer reads the package's end (its metadata) first and skips it in the main pass, so after a
            // restart (progress picked up from its read position) the count ends short of the size: 98% then quiet
            // is delivered. A cancel is told apart by the installer hanging up mid-transfer (checked before this).
            int delivered = s->size > 0 && (s->served >= s->size - s->size / 50 || s->end_seen);
            if (now - s->saved_ms >= save_every && s->served != s->saved_served) { // keep progress across restarts
                s->saved_served = s->served, s->saved_ms = now;
                save_streams_locked();
            }
            int64_t quiet = now - (s->last_ms > s->ins_started_ms ? s->last_ms : s->ins_started_ms);
            int64_t there = now - away; // how long the console has been here
            int hung_up = s->gone_ms && s->gone_ms >= s->last_ms - 2000 && s->served < s->size;
            int was = s->outcome;
            s->outcome = STREAM_GOES_ON;
            if (!s->active && delivered && !hung_up && quiet > quiet_done) {
                s->outcome = STREAM_DELIVERED;
                s->ins_err[0] = 0;
            } else if (!s->active && !delivered && hung_up && now - s->last_ms > quiet_cancel && there > quiet_cancel) {
                s->outcome = STREAM_HUNG_UP; // mid-transfer, and it has not come back: cancelled on the PS5
                snprintf(s->ins_err, sizeof s->ins_err,
                         "stopped on the PS5 at %.1f of %.1f GB (cancelled there, or the install failed)",
                         s->served / 1e9, s->size / 1e9);
            }
            if (!s->active && !delivered && quiet > quiet_stall && there > quiet_stall) {
                s->outcome = STREAM_STALLED;
                snprintf(s->ins_err, sizeof s->ins_err,
                         "the PS5 stopped downloading the package at %lld of %lld bytes", (long long)s->served,
                         (long long)s->size);
            }
            if (s->outcome == was) continue;
            static const char *const what[] = {"goes on", "delivered", "the PS5 stopped pulling", "the PS5 hung up"};
            plat_log("install %.8s: %s at %lld/%lld", s->token, what[s->outcome], (long long)s->served, (long long)s->size);
            if (s->owned || s->outcome == STREAM_GOES_ON) continue;
            s->ins = s->outcome == STREAM_DELIVERED ? 9 : s->outcome == STREAM_HUNG_UP ? 5 : 4;
            if (s->ins == 9) snprintf(s->ins_err, sizeof s->ins_err, "%s", UNCONFIRMED);
            s->ins_finished_ms = now;
            save_streams_locked();
        }
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}

static void start_monitor(void) { plat_start_thread(monitor_thread, NULL); }

static void clear_slot_locked(stream_t *s) {
    free(s->link);
    if (s->direct) memset(s->direct, 0, strlen(s->direct)), free(s->direct);
    pthread_cond_destroy(&s->cv);
    memset(s, 0, sizeof *s);
}

// Removes a finished or failed install (or a plain stream) from the list. force: a running install is stopped
// first (no more data for the PS5, so its install stops there) and removed once nothing uses it.
int stream_remove(const char *id, int force) {
    pthread_mutex_lock(&g_lock);
    int rc = -1;
    for (int i = 0; i < MAX_STREAMS; i++) {
        stream_t *s = &g_streams[i];
        if (!s->token[0] || strncmp(s->token, id, strlen(id)) || strlen(id) < 8) continue;
        if (s->active || s->ins == 1 || s->ins == 2) {
            if (!force) break;
            s->stopping = 1, s->ra_quit = 1;
            s->ins = 5;
            s->ins_finished_ms = plat_now_ms();
            snprintf(s->ins_err, sizeof s->ins_err, "You stopped it.");
            pthread_cond_broadcast(&s->cv);
            save_streams_locked();
            plat_log("install %.8s: stop requested", s->token);
            pthread_mutex_unlock(&g_lock);
            pthread_once(&g_monitor_once, start_monitor); // it removes the stream once it is idle
            return 0;
        }
        s->ra_quit = 1; // the read-ahead thread idles a while after the last request: stop it first
        for (int w = 0; s->ra_running && w < 50; w++) {
            struct timeval tv;
            gettimeofday(&tv, NULL);
            struct timespec ts = {tv.tv_sec, (tv.tv_usec + 100000L) * 1000L};
            if (ts.tv_nsec >= 1000000000L) ts.tv_sec++, ts.tv_nsec -= 1000000000L;
            pthread_cond_timedwait(&s->cv, &g_lock, &ts);
        }
        if (strncmp(s->token, id, strlen(id))) break; // it went meanwhile
        if (s->ra_running || s->active) { // it is read again
            s->ra_quit = 0;
            break;
        }
        clear_slot_locked(s);
        save_streams_locked();
        rc = 0;
        break;
    }
    pthread_mutex_unlock(&g_lock);
    return rc;
}

static void view_locked(const stream_t *s, stream_view *v) {
    const int64_t now = plat_now_ms();
    memset(v, 0, sizeof *v);
    snprintf(v->token, sizeof v->token, "%s", s->token);
    snprintf(v->kind, sizeof v->kind, "%s", s->kind);
    snprintf(v->name, sizeof v->name, "%s", s->name);
    snprintf(v->content_id, sizeof v->content_id, "%s", s->content_id);
    snprintf(v->status, sizeof v->status, "%s", s->ins_status);
    snprintf(v->error, sizeof v->error, "%s", s->ins_err);
    v->size = s->size, v->served = s->served, v->ins_done = s->ins_done, v->ins_total = s->ins_total, v->ahead = s->ahead;
    v->requests = s->requests, v->active = s->active, v->ins = s->ins, v->outcome = s->outcome;
    v->idle_s = (now - s->last_ms) / 1000;
    v->ins_age_s = s->ins ? (now - s->ins_started_ms) / 1000 : -1;
    v->report_age_s = s->ins ? (now - s->ins_report_ms) / 1000 : -1;
    v->ins_time_s = s->ins_finished_ms > s->ins_started_ms ? (s->ins_finished_ms - s->ins_started_ms) / 1000 : -1;
    v->speed = s->speed, v->net_speed = s->net_speed;
    v->speed_ok = s->sp_n >= 11; // >= 10 s measured
    v->conns = s->conns, v->conns_busy = s->conns_busy;
    const int samples = s->sp_n < SP_RING ? s->sp_n : SP_RING;
    int ps5 = 0;
    for (int i = 0; i < samples; i++) ps5 += s->sp_ps5[i];
    v->pace = !s->conns || !v->speed_ok ? "" : 2 * ps5 >= samples ? "ps5" : "download";
}

int stream_get(const char *token, stream_view *v) {
    pthread_mutex_lock(&g_lock);
    const stream_t *s = find_locked(token);
    if (s) view_locked(s, v);
    pthread_mutex_unlock(&g_lock);
    return s ? 0 : -1;
}

void stream_view_json(const stream_view *v, sbuf *out) {
    sb_printf(out, "{\"id\":\"%.8s\",\"kind\":\"%s\",\"size\":%lld,\"served\":%lld,\"requests\":%d,\"active\":%d,"
                   "\"idle_s\":%lld,\"install\":\"%s\",\"ins_done\":%lld,\"ins_total\":%lld,"
                   "\"ins_age_s\":%lld,\"report_age_s\":%lld,\"ins_time_s\":%lld,\"speed\":%.0f,"
                   "\"net_speed\":%.0f,\"ahead\":%lld,\"conns\":%d,\"conns_busy\":%d,\"pace\":\"%s\",\"speed_ok\":%s,\"name\":",
              v->token, v->kind, v->size, v->served, v->requests, v->active, v->idle_s, iq_state_name(v->ins), v->ins_done,
              v->ins_total, v->ins_age_s, v->report_age_s, v->ins_time_s, v->speed, v->net_speed, v->ahead,
              v->conns, v->conns_busy, v->pace, v->speed_ok ? "true" : "false");
    sb_json_str(out, v->name);
    sb_puts(out, ",\"status\":");
    sb_json_str(out, v->status);
    sb_puts(out, ",\"error\":");
    sb_json_str(out, v->error);
    sb_puts(out, ",\"content_id\":");
    sb_json_str(out, v->content_id);
}

void stream_list_json(sbuf *out, int first) {
    for (int i = 0; i < MAX_STREAMS; i++) {
        stream_view v;
        pthread_mutex_lock(&g_lock);
        const int show = g_streams[i].token[0] && !g_streams[i].owned;
        if (show) view_locked(&g_streams[i], &v);
        pthread_mutex_unlock(&g_lock);
        if (!show) continue;
        if (!first) sb_puts(out, ",");
        stream_view_json(&v, out);
        sb_puts(out, "}");
        first = 0;
    }
}
