// Shared HTTPS client (libcurl) and per-provider credential storage.
// Credentials are never logged and never sent to the browser.
#include "app.h"

#include <curl/curl.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// ---------- providers and their stored keys ----------

const provider providers[PROV_COUNT] = {
    {"torbox", "TorBox", "torbox-key.txt"},
    {"realdebrid", "Real-Debrid", "realdebrid-token.txt"},
    {"premiumize", "Premiumize", "premiumize-token.txt"},
    {"alldebrid", "AllDebrid", "alldebrid-key.txt"},
};

static pthread_mutex_t g_cred_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_cred_path[PROV_COUNT][600];

int prov_find(const char *id) {
    for (int i = 0; i < PROV_COUNT; i++)
        if (id && !strcmp(id, providers[i].id)) return i;
    return -1;
}

const char *cred_path(int p) {
    if (!g_cred_path[p][0]) snprintf(g_cred_path[p], sizeof g_cred_path[p], "%s/%s", plat_app_dir(), providers[p].key_file);
    return g_cred_path[p];
}

int cred_get(int p, char *out, size_t len) {
    pthread_mutex_lock(&g_cred_lock);
    int rc = -1;
    FILE *f = fopen(cred_path(p), "r");
    if (f) {
        if (fgets(out, (int)len, f)) {
            out[strcspn(out, "\r\n")] = 0;
            rc = out[0] ? 0 : -1;
        }
        fclose(f);
    }
    pthread_mutex_unlock(&g_cred_lock);
    return rc;
}

int cred_set(int p, const char *key) {
    pthread_mutex_lock(&g_cred_lock);
    int rc = -1;
    int fd = open(cred_path(p), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        size_t n = strlen(key);
        rc = write(fd, key, n) == (ssize_t)n ? 0 : -1;
        close(fd);
    }
    pthread_mutex_unlock(&g_cred_lock);
    return rc;
}

void cred_clear(int p) {
    pthread_mutex_lock(&g_cred_lock);
    unlink(cred_path(p));
    pthread_mutex_unlock(&g_cred_lock);
}

// ---------- HTTPS ----------
static size_t to_sbuf(char *p, size_t sz, size_t n, void *ud);
static int host_has_suffix(const char *host, const char *domain);

// The console gives sockets a 64 KiB receive buffer, which caps one connection at window / RTT (about 1.2 MB/s at
// 60 ms). Probe descending sizes without shrinking the system default, and record what the kernel granted.
static int big_rcvbuf(void *ud, curl_socket_t fd, curlsocktype purpose) {
    if (purpose != CURLSOCKTYPE_IPCXN) return CURL_SOCKOPT_OK;
    net_sock_info *si = ud;
    int before = 0, after = 0, last_err = 0;
    socklen_t l = sizeof before;
    if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &before, &l)) {
        last_err = errno;
        before = 0;
    }
    after = before;
    static const int sizes[] = {4 << 20, 3 << 20, 2 << 20, 1536 << 10, 1 << 20, 896 << 10, 768 << 10, 512 << 10, 384 << 10, 256 << 10};
    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++) {
        if (sizes[i] <= before) break;
        int got = 0;
        l = sizeof got;
        if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sizes[i], sizeof sizes[i])) {
            last_err = errno;
            continue;
        }
        if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &l)) {
            last_err = errno;
            continue;
        }
        after = got;
        if (got > before || got >= sizes[i] / 2) {
            last_err = 0;
            break;
        }
    }
    if (si) {
        si->before = before;
        si->after = after;
        si->err = last_err;
    }
    return CURL_SOCKOPT_OK;
}

// DNS over HTTPS for public host names, with numeric bootstrap endpoints so resolving them never depends on DNS.
// Non-public/local names and numeric hosts stay on the system resolver. Which endpoint answers is found out on a thread of its own:
// no request waits for that, it uses the system resolver until one is found. After a failure the next look comes later each time.
static pthread_mutex_t g_doh_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_doh_enabled = -1; // -1 untested, 0 disabled/cooldown, 1 enabled
static int g_doh_probing;
static int g_doh_failures; // in a row
static int64_t g_doh_next_probe_ms;
static char g_doh_url[64];
static const struct {
    const char *url;
    const char *probe_url;
} kDohEndpoints[] = {
    {"https://1.1.1.1/dns-query", "https://1.1.1.1/dns-query?name=example.com&type=A"},
    {"https://1.0.0.1/dns-query", "https://1.0.0.1/dns-query?name=example.com&type=A"},
    {"https://8.8.8.8/dns-query", "https://8.8.8.8/resolve?name=example.com&type=A"},
    {"https://8.8.4.4/dns-query", "https://8.8.4.4/resolve?name=example.com&type=A"},
};
#define DOH_PROBE_TIMEOUT_MS 1500
#define DOH_CONNECT_MS 8000 // a request that asks DoH for its name: the lookup and connecting together

static int doh_public_host(const char *url) {
    char host[256];
    net_host_of(url, host, sizeof host);
    if (!host[0] || strchr(host, ':') || strchr(host, '%')) return 0; // IPv6 literals do not need DNS
    size_t hl = strlen(host);
    while (hl > 1 && host[hl - 1] == '.') host[--hl] = 0; // a root dot does not make a name public
    struct in_addr v4;
    if (inet_pton(AF_INET, host, &v4) == 1) return 0; // IPv4 literal
    if (!strchr(host, '.')) return 0;                  // single-label/local name
    if (!strcmp(host, "localhost") || !strncmp(host, "localhost.", 10)) return 0;
    static const char *const local_suffixes[] = {".local", ".localhost", ".localdomain", ".lan", ".home",
                                                 ".internal", ".intranet", ".corp", ".arpa"};
    for (unsigned i = 0; i < sizeof local_suffixes / sizeof *local_suffixes; i++)
        if (host_has_suffix(host, local_suffixes[i])) return 0;
    return 1;
}

static int doh_status_zero(const char *body) {
    if (!body) return 0;
    const char *p = strstr(body, "\"Status\"");
    if (!p) return 0;
    p += 8;
    while (*p == ' ' || *p == '\t') p++;
    if (*p++ != ':') return 0;
    while (*p == ' ' || *p == '\t') p++;
    return *p == '0';
}

// One probe request to a numeric DoH endpoint. No DNS and no DoH are used by this request itself.
static int doh_probe_endpoint(const char *probe_url) {
    CURL *c = curl_easy_init();
    if (!c) return 0;
    sbuf body;
    sb_init(&body);
    const char *url = probe_url;
    struct curl_blob blob = {(void *)cacert_pem, cacert_pem_len, CURL_BLOB_NOCOPY};
    struct curl_slist *hdr = curl_slist_append(NULL, "Accept: application/dns-json");
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &blob);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, APP_NAME "/" APP_VERSION);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, (long)DOH_PROBE_TIMEOUT_MS);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, (long)DOH_PROBE_TIMEOUT_MS);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
#ifdef __PROSPERO__
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
#endif
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    int ok = rc == CURLE_OK && status == 200 && doh_status_zero(body.data);
    curl_slist_free_all(hdr);
    curl_easy_cleanup(c);
    sb_free(&body);
    return ok;
}

static int64_t doh_wait_ms_locked(void) { // 1, 5, 15, then 30 minutes
    static const int minutes[] = {1, 5, 15, 30};
    int n = g_doh_failures < 4 ? g_doh_failures : 3;
    g_doh_failures++;
    return (int64_t)minutes[n] * 60 * 1000;
}

static void *doh_probe_thread(void *arg) {
    (void)arg;
    const char *chosen = NULL;
    for (unsigned i = 0; i < sizeof kDohEndpoints / sizeof *kDohEndpoints && !chosen; i++)
        if (doh_probe_endpoint(kDohEndpoints[i].probe_url)) chosen = kDohEndpoints[i].url;
    pthread_mutex_lock(&g_doh_lock);
    g_doh_probing = 0;
    g_doh_enabled = chosen != NULL;
    if (chosen) {
        snprintf(g_doh_url, sizeof g_doh_url, "%s", chosen);
        plat_log("doh: using %s for public names", chosen);
    } else {
        int64_t wait = doh_wait_ms_locked();
        g_doh_next_probe_ms = plat_now_ms() + wait;
        plat_log("doh: unavailable, using system DNS, next look in %d minutes", (int)(wait / 60000));
    }
    pthread_mutex_unlock(&g_doh_lock);
    return NULL;
}

// The DoH endpoint for this request, 0 when it has to use the system resolver. Returns at once.
static int doh_url_for_request(const char *url, char *out, size_t len) {
    if (!len || !doh_public_host(url)) return 0;
    pthread_mutex_lock(&g_doh_lock);
    int use = g_doh_enabled == 1;
    if (use) snprintf(out, len, "%s", g_doh_url);
    int look = !use && !g_doh_probing && (g_doh_enabled < 0 || plat_now_ms() >= g_doh_next_probe_ms);
    if (look) g_doh_probing = 1;
    pthread_mutex_unlock(&g_doh_lock);
    if (look && plat_start_thread(doh_probe_thread, NULL)) {
        pthread_mutex_lock(&g_doh_lock);
        g_doh_probing = 0, g_doh_enabled = 0;
        g_doh_next_probe_ms = plat_now_ms() + 60 * 1000;
        pthread_mutex_unlock(&g_doh_lock);
    }
    return use;
}

int net_doh_setup(void *h, const char *url) {
    char endpoint[sizeof g_doh_url];
    if (!h || !url || !doh_url_for_request(url, endpoint, sizeof endpoint)) return 0;
    curl_easy_setopt((CURL *)h, CURLOPT_DOH_URL, endpoint);
    return 1;
}

// Was this request lost for want of the server's address? A DoH server that has gone silent gives no resolver error: the time to
// connect runs out before there is an address to connect to.
static int doh_no_address(CURL *c, CURLcode rc) {
    if (rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_COULDNT_RESOLVE_PROXY) return 1;
    if (rc != CURLE_OPERATION_TIMEDOUT) return 0;
    curl_off_t found = 0;
    char *ip = NULL;
    curl_easy_getinfo(c, CURLINFO_NAMELOOKUP_TIME_T, &found);
    curl_easy_getinfo(c, CURLINFO_PRIMARY_IP, &ip);
    return !found && !(ip && ip[0]);
}

int net_doh_failed(void *h, int rc) {
    if (!doh_no_address((CURL *)h, (CURLcode)rc)) return 0;
    pthread_mutex_lock(&g_doh_lock);
    int was_enabled = g_doh_enabled == 1;
    int64_t wait = was_enabled ? doh_wait_ms_locked() : 0;
    if (was_enabled) g_doh_enabled = 0, g_doh_next_probe_ms = plat_now_ms() + wait;
    pthread_mutex_unlock(&g_doh_lock);
    if (was_enabled) plat_log("doh: lookup failed, using system DNS for %d minutes", (int)(wait / 60000));
    return was_enabled;
}

// Perform one easy request with DoH when available for a public host name. Without an address from there it is sent once more through
// the system resolver: nothing had been sent yet.
int net_doh_perform(void *h, const char *url) {
    CURL *c = h;
    int applied = net_doh_setup(c, url);
    if (applied) curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, (long)DOH_CONNECT_MS);
    CURLcode rc = curl_easy_perform(c);
    if (applied && net_doh_failed(c, (int)rc)) {
        curl_easy_setopt(c, CURLOPT_DOH_URL, NULL);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
        rc = curl_easy_perform(c);
    } else if (applied && rc == CURLE_OK) {
        pthread_mutex_lock(&g_doh_lock);
        g_doh_failures = 0; // it does its work
        pthread_mutex_unlock(&g_doh_lock);
    }
    return (int)rc;
}

void net_apply(void *h) {
    CURL *c = h;
    struct curl_blob blob = {(void *)cacert_pem, cacert_pem_len, CURL_BLOB_NOCOPY};
    curl_easy_setopt(c, CURLOPT_CAINFO_BLOB, &blob);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, APP_NAME "/" APP_VERSION);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, big_rcvbuf);
    curl_easy_setopt(c, CURLOPT_SOCKOPTDATA, NULL);
#ifdef __PROSPERO__
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
#endif
}

void net_apply_dl(void *h, net_sock_info *si) {
    CURL *c = h;
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_SOCKOPTDATA, si);
    curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 128L * 1024);
}

void net_host_of(const char *url, char *out, size_t len) {
    if (!len) return;
    out[0] = 0;
    if (!url) return;
    const char *s = strstr(url, "://");
    s = s ? s + 3 : url;
    const char *end = s + strcspn(s, "/?#");
    const char *at = memchr(s, '@', (size_t)(end - s));
    if (at) s = at + 1;
    if (*s == '[') {
        const char *rb = memchr(s, ']', (size_t)(end - s));
        if (rb) end = rb + 1;
    } else {
        const char *colon = memchr(s, ':', (size_t)(end - s));
        if (colon) end = colon;
    }
    size_t n = (size_t)(end - s);
    if (n >= len) n = len - 1;
    for (size_t i = 0; i < n; i++) out[i] = (char)tolower((unsigned char)s[i]);
    out[n] = 0;
}

static int host_has_suffix(const char *host, const char *domain) {
    size_t hl = strlen(host), dl = strlen(domain);
    if (hl == dl) return !strcmp(host, domain);
    return hl > dl && host[hl - dl - 1] == '.' && !strcmp(host + hl - dl, domain);
}

static int host_in(const char *url, const char *const *domains, unsigned n) {
    char host[256];
    net_host_of(url, host, sizeof host);
    for (unsigned i = 0; host[0] && i < n; i++)
        if (host_has_suffix(host, domains[i])) return 1;
    return 0;
}

int net_is_torbox_cdn(const char *url) {
    static const char *const domains[] = {"tb-cdn.pw", "tb-cdn.to", "tb-cdn.earth", "tb-cdn.st", "tb-cdn.io", "tb-cdn.cx", "tb-cdn.sh"};
    if (host_in(url, domains, sizeof domains / sizeof *domains)) return 1;
    char host[256];
    net_host_of(url, host, sizeof host);
    if (!strcmp(host, "storage.torbox.app")) return 1;
    return !strncmp(host, "storage-", 8) && host_has_suffix(host, "torbox.app");
}

int net_is_rd_cdn(const char *url) {
    static const char *const domains[] = {"real-debrid.com", "realdebrid.com"};
    return host_in(url, domains, sizeof domains / sizeof *domains);
}

int net_is_pm_cdn(const char *url) {
    static const char *const domains[] = {"premiumize.me", "energycdn.com", "pmcdn.net"};
    return host_in(url, domains, sizeof domains / sizeof *domains);
}

int net_is_ad_cdn(const char *url) {
    static const char *const domains[] = {"debrid.it", "alldebrid.com"};
    return host_in(url, domains, sizeof domains / sizeof *domains);
}

int net_is_debrid_cdn(const char *url) {
    static const char *const domains[] = {"real-debrid.com", "premiumize.me"};
    return net_is_torbox_cdn(url) || net_is_ad_cdn(url) || host_in(url, domains, sizeof domains / sizeof *domains);
}

static size_t to_sbuf(char *p, size_t sz, size_t n, void *ud) {
    sbuf *b = ud;
    if (b->len + sz * n > 64u * 1024 * 1024) return 0; // a list never gets this big
    return sb_add(b, p, sz * n) ? 0 : sz * n;
}

static size_t total_header(char *p, size_t sz, size_t n, void *ud) {
    size_t len = sz * n;
    if (len > 14 && !strncasecmp(p, "X-Total-Count:", 14)) *(long long *)ud = atoll(p + 14);
    return len;
}

static int request(const char *method, const char *url, const char *bearer, const char *form, long timeout_ms, sbuf *body,
                   long long *total, char *err, size_t errlen) {
    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(err, errlen, "curl init failed");
        return 0;
    }
    char auth[600];
    snprintf(auth, sizeof auth, "Authorization: Bearer %s", bearer ? bearer : "");
    struct curl_slist *hdr = bearer ? curl_slist_append(NULL, auth) : NULL;
    memset(auth, 0, sizeof auth);
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    if (hdr) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    if (!strcmp(method, "POST")) curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, form ? form : "");
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, ""); // lists compress well
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
    if (total) {
        *total = -1;
        curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, total_header);
        curl_easy_setopt(c, CURLOPT_HEADERDATA, total);
    }
    CURLcode rc = (CURLcode)net_doh_perform(c, url);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    else snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    curl_slist_free_all(hdr);
    curl_easy_cleanup(c);
    return (int)status;
}

int net_request(const char *method, const char *url, const char *bearer, const char *form, sbuf *body,
                long long *total, char *err, size_t errlen) {
    return request(method, url, bearer, form, 60000, body, total, err, errlen);
}

int net_request_within(const char *method, const char *url, const char *bearer, const char *form, long timeout_ms, sbuf *body,
                       char *err, size_t errlen) {
    return request(method, url, bearer, form, timeout_ms, body, NULL, err, errlen);
}

int net_get_within(const char *url, long timeout_ms, sbuf *body) {
    CURL *c = curl_easy_init();
    if (!c) return 0;
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
    long status = 0;
    if ((CURLcode)net_doh_perform(c, url) == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    return (int)status;
}

int net_json(const char *url, const char *json, sbuf *body, char *err, size_t errlen) {
    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(err, errlen, "curl init failed");
        return 0;
    }
    struct curl_slist *hdr = curl_slist_append(NULL, "Content-Type: application/json");
    struct curl_slist *hdr2 = hdr ? curl_slist_append(hdr, "Accept: application/json") : NULL;
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr2 ? hdr2 : hdr);
    curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, json ? json : "{}");
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
    CURLcode rc = (CURLcode)net_doh_perform(c, url);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    else snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    curl_slist_free_all(hdr2 ? hdr2 : hdr);
    curl_easy_cleanup(c);
    return (int)status;
}

int net_request_json(const char *method, const char *url, const char *bearer, const char *json, long timeout_ms, sbuf *body,
                     char *err, size_t errlen) {
    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(err, errlen, "curl init failed");
        return 0;
    }
    struct curl_slist *hdr = curl_slist_append(NULL, "Content-Type: application/json");
    hdr = curl_slist_append(hdr, "Accept: application/json");
    char auth[600];
    if (bearer) {
        snprintf(auth, sizeof auth, "Authorization: Bearer %s", bearer);
        hdr = curl_slist_append(hdr, auth);
    }
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    if (!strcmp(method, "POST")) curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, json ? json : "{}");
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms > 0 ? timeout_ms : 10000L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
    CURLcode rc = (CURLcode)net_doh_perform(c, url);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    else snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    if (bearer) memset(auth, 0, sizeof auth);
    curl_slist_free_all(hdr);
    curl_easy_cleanup(c);
    return (int)status;
}

int net_form_within(const char *url, const char *bearer, const char *form, long timeout_ms, sbuf *body, char *err,
                    size_t errlen) {
    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(err, errlen, "curl init failed");
        return 0;
    }
    struct curl_slist *hdr = curl_slist_append(NULL, "Content-Type: application/x-www-form-urlencoded");
    char auth[600];
    if (bearer) {
        snprintf(auth, sizeof auth, "Authorization: Bearer %s", bearer);
        hdr = curl_slist_append(hdr, auth);
    }
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, form ? form : "");
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms > 0 ? timeout_ms : 10000L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
    CURLcode rc = (CURLcode)net_doh_perform(c, url);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    else snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    if (bearer) memset(auth, 0, sizeof auth);
    curl_slist_free_all(hdr);
    curl_easy_cleanup(c);
    return (int)status;
}

int net_multipart(const char *url, const char *bearer, const char *fields[][2], int n, long timeout_ms, sbuf *body,
                  char *err, size_t errlen) {
    static const char *const boundary = "----DebridManagerBoundary7d93";
    sbuf payload;
    sb_init(&payload);
    for (int i = 0; i < n; i++) {
        sb_printf(&payload, "--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n", boundary, fields[i][0],
                  fields[i][1] ? fields[i][1] : "");
    }
    sb_printf(&payload, "--%s--\r\n", boundary);
    if (!payload.data) {
        snprintf(err, errlen, "out of memory");
        return 0;
    }
    CURL *c = curl_easy_init();
    if (!c) {
        sb_free(&payload);
        snprintf(err, errlen, "curl init failed");
        return 0;
    }
    char ctype[128], auth[600];
    snprintf(ctype, sizeof ctype, "Content-Type: multipart/form-data; boundary=%s", boundary);
    struct curl_slist *hdr = curl_slist_append(NULL, ctype);
    if (bearer) {
        snprintf(auth, sizeof auth, "Authorization: Bearer %s", bearer);
        hdr = curl_slist_append(hdr, auth);
    }
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, payload.data);
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)payload.len);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeout_ms > 0 ? timeout_ms : 20000L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_sbuf);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, body);
    CURLcode rc = (CURLcode)net_doh_perform(c, url);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    else snprintf(err, errlen, "%s", curl_easy_strerror(rc));
    if (bearer) memset(auth, 0, sizeof auth);
    curl_slist_free_all(hdr);
    curl_easy_cleanup(c);
    sb_free(&payload);
    return (int)status;
}
