// TorBox's other servers.
//
// TorBox keeps a file on servers in several regions, and a download link works on each of them. A server that takes no
// connection from this console (they refuse one for minutes after many requests) is passed over for the nearest other one
// that is in reach. Never one on another continent: that one would be slower than waiting.
#include "app.h"
#include <curl/curl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SERVERS 48
#define PASS_OVER_MS (5 * 60 * 1000)
#define LIST_MS (24ll * 60 * 60 * 1000)
#define ASK_AGAIN_MS 60000 // after an answer that was no list
#define FARTHEST_KM 3000.0

typedef struct {
    char host[128]; // as it stands in a link, a port included
    double km2;     // how far from the server TorBox calls the closest, squared
    int64_t failed_until;
} server;

static server g_list[MAX_SERVERS]; // nearest first
static int g_n;
static int64_t g_read_ms, g_asked_ms;
static server g_failed[MAX_SERVERS]; // hosts that are not on the list can fail too
static int g_nf;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int is_torbox(const char *url) {
#ifndef __PROSPERO__
    if (getenv("TORBOX_API_BASE")) return 1; // host tests: tests/mock_torbox.py plays the servers
#endif
    return net_is_torbox_cdn(url);
}

// The host of a link, its port included; *path is what comes after it.
static int host_of(const char *url, char *out, size_t len, const char **path) {
    const char *h = strstr(url, "://");
    if (!h) return -1;
    h += 3;
    size_t n = strcspn(h, "/?#");
    if (!n || n >= len || memchr(h, '@', n)) return -1;
    memcpy(out, h, n);
    out[n] = 0;
    if (path) *path = h + n;
    return 0;
}

// "nexus-1.weur.tb-cdn.st" -> "weur"
static void region_of(const char *host, char out[64]) {
    const char *a = strchr(host, '.'), *b = a ? strchr(a + 1, '.') : NULL;
    snprintf(out, 64, "%.*s", b ? (int)(b - a - 1) : 0, b ? a + 1 : "");
}

static int64_t failed_until_locked(const char *host) {
    for (int i = 0; i < g_nf; i++)
        if (!strcmp(g_failed[i].host, host)) return g_failed[i].failed_until;
    return 0;
}

static void mark_failed_locked(const char *host, int64_t now) {
    int at = -1;
    for (int i = 0; i < g_nf && at < 0; i++)
        if (!strcmp(g_failed[i].host, host) || g_failed[i].failed_until < now) at = i;
    if (at < 0) at = g_nf < MAX_SERVERS ? g_nf++ : 0;
    snprintf(g_failed[at].host, sizeof g_failed[at].host, "%s", host);
    g_failed[at].failed_until = now + PASS_OVER_MS;
}

// Squared kilometres between two places. Flat, which is right to a few percent within FARTHEST_KM, and needs no libm.
static double km2(double lat1, double lng1, double lat2, double lng2) {
    const double rad = 3.14159265358979 / 180, earth = 6371;
    double dlng = lng1 - lng2, m = (lat1 + lat2) / 2 * rad;
    if (dlng > 180) dlng -= 360;
    if (dlng < -180) dlng += 360;
    double c = 1 - m * m / 2 + m * m * m * m / 24 - m * m * m * m * m * m / 720; // cos(m)
    double x = dlng * rad * c * earth, y = (lat1 - lat2) * rad * earth;
    return x * x + y * y;
}

static int by_distance(const void *a, const void *b) {
    double x = ((const server *)a)->km2, y = ((const server *)b)->km2;
    return x < y ? -1 : x > y;
}

// Reads TorBox's list of servers. Those too far from the one it calls the closest are left out.
static int parse(const char *body, server *out) {
    typedef struct {
        server s;
        double lat, lng;
    } row;
    row *rows = calloc(MAX_SERVERS, sizeof *rows);
    int n = 0, nearest = -1, kept = 0;
    const char *data = json_find(body, "data");
    for (const char *e = data ? json_array_first(data) : NULL; rows && e && n < MAX_SERVERS; e = json_array_next(e)) {
        char url[512] = "";
        const char *at = json_find(e, "coordinates"), *lat = at ? json_find(at, "lat") : NULL, *lng = at ? json_find(at, "lng") : NULL;
        if (!lat || !lng || json_string(json_find(e, "url"), url, sizeof url) || !is_torbox(url)) continue;
        if (host_of(url, rows[n].s.host, sizeof rows[n].s.host, NULL)) continue;
        rows[n].lat = strtod(lat, NULL), rows[n].lng = strtod(lng, NULL);
        if (json_bool(json_find(e, "closest")) == 1) nearest = n;
        n++;
    }
    for (int i = 0; i < n && nearest >= 0; i++) { // without the closest there is no telling which are far
        // 0,0: a name that stands for many places, and leads to one nearby
        rows[i].s.km2 = !rows[i].lat && !rows[i].lng ? 1 : km2(rows[i].lat, rows[i].lng, rows[nearest].lat, rows[nearest].lng);
        if (rows[i].s.km2 <= FARTHEST_KM * FARTHEST_KM) out[kept++] = rows[i].s;
    }
    free(rows);
    qsort(out, (size_t)kept, sizeof *out, by_distance);
    return kept;
}

static void refresh_list(void) {
    pthread_mutex_lock(&g_lock);
    int64_t now = plat_now_ms();
    int fresh = (g_n && now - g_read_ms < LIST_MS) || (g_asked_ms && now - g_asked_ms < ASK_AGAIN_MS);
    if (!fresh) g_asked_ms = now;
    pthread_mutex_unlock(&g_lock);
    if (fresh) return;
    sbuf b;
    sb_init(&b);
    server *list = calloc(MAX_SERVERS, sizeof *list);
    int n = list && tb_get_public("speedtest?test_length=short", 4000, &b) == 200 && b.data ? parse(b.data, list) : 0;
    if (n) {
        pthread_mutex_lock(&g_lock);
        memcpy(g_list, list, sizeof g_list);
        g_n = n;
        g_read_ms = plat_now_ms();
        pthread_mutex_unlock(&g_lock);
    }
    free(list);
    sb_free(&b);
}

int tbs_passed_over(const char *url) {
    char host[128];
    if (host_of(url, host, sizeof host, NULL)) return 0;
    pthread_mutex_lock(&g_lock);
    int yes = failed_until_locked(host) > plat_now_ms();
    pthread_mutex_unlock(&g_lock);
    return yes;
}

int tbs_elsewhere(const char *url, int failed, char *out, size_t len) {
    char host[128], tried[MAX_SERVERS + 1][64], region[64];
    const char *path;
    if (!is_torbox(url) || host_of(url, host, sizeof host, &path)) return 0;
    if (failed) {
        pthread_mutex_lock(&g_lock);
        mark_failed_locked(host, plat_now_ms());
        pthread_mutex_unlock(&g_lock);
    }
    refresh_list();
    int found = 0, nt = 0;
    pthread_mutex_lock(&g_lock);
    int64_t now = plat_now_ms();
    // The other servers of a region tend to fail with it, so a region with a failure goes last.
    region_of(host, tried[nt++]);
    for (int i = 0; i < g_nf; i++)
        if (g_failed[i].failed_until > now) region_of(g_failed[i].host, tried[nt++]);
    for (int again = 0; again < 2 && !found; again++)
        for (int i = 0; i < g_n && !found; i++) {
            int was_tried = 0;
            region_of(g_list[i].host, region);
            for (int k = 0; k < nt; k++) was_tried |= !strcmp(tried[k], region);
            if (was_tried != again || !strcmp(g_list[i].host, host) || failed_until_locked(g_list[i].host) > now) continue;
            int n = snprintf(out, len, "%.*s%s%s", (int)(strstr(url, "://") + 3 - url), url, g_list[i].host, path);
            found = n > 0 && (size_t)n < len;
        }
    pthread_mutex_unlock(&g_lock);
    return found;
}
