// What a package is, read from its header through its link, and what to ask before it is installed.
//
// The console installs whatever it is given: a full game replaces the installed one, an older version replaces a newer one, and
// an update without its game fails after the whole download. So the service looks first. Only a package that cannot be
// installed is refused; everything the player may want on purpose is a question.
#include "app.h"
#include <curl/curl.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ---------- reading a part of the file through its link ----------

#define BLOCK (256 * 1024) // a header and what it points to are read in a few requests of this size
#define BLOCKS 8

typedef struct {
    const inst_source *src;
    char *direct;
    int64_t size;
    int renewed;
    unsigned tick;
    struct {
        int64_t at; // -1 = empty
        size_t len;
        unsigned used;
        unsigned char *data;
    } b[BLOCKS];
} remote;

typedef struct {
    unsigned char *data;
    size_t len, room;
} sink;

static size_t take(char *p, size_t sz, size_t n, void *ud) {
    sink *s = ud;
    size_t k = sz * n, fits = s->room - s->len;
    if (k < fits) fits = k;
    memcpy(s->data + s->len, p, fits);
    s->len += fits;
    return fits == k ? k : 0; // a server that sends more than was asked: stop there
}

static int fetch(const char *url, int64_t at, unsigned char *data, size_t len) {
    CURL *c = curl_easy_init();
    if (!c) return -1;
    char range[64];
    snprintf(range, sizeof range, "%lld-%lld", (long long)at, (long long)(at + (int64_t)len - 1));
    sink s = {data, 0, len};
    net_apply_dl(c, NULL);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_RANGE, range);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L + (long)(len >> 18)); // a table of checksums can be 10 MB
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    net_doh_perform(c, url);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    return code == 206 && s.len == len ? 0 : -1;
}

// The same, once more with a new link when this one does not give the bytes.
static int fetch_again(remote *r, int64_t at, unsigned char *data, size_t len) {
    if (!fetch(r->direct, at, data, len)) return 0;
    char name[256] = "", err[300] = "";
    int64_t size = 0;
    return r->renewed++ || stream_resolve(r->src, r->direct, 4096, name, sizeof name, &size, err, sizeof err) || size != r->size ||
           fetch(r->direct, at, data, len) ? -1 : 0;
}

static int read_block(remote *r, int64_t at, size_t *slot) {
    size_t old = 0;
    for (size_t i = 0; i < BLOCKS; i++) {
        if (r->b[i].at == at) {
            r->b[i].used = ++r->tick;
            *slot = i;
            return 0;
        }
        if (r->b[i].used < r->b[old].used) old = i;
    }
    if (!r->b[old].data && !(r->b[old].data = malloc(BLOCK))) return -1;
    size_t len = r->size - at < BLOCK ? (size_t)(r->size - at) : BLOCK;
    r->b[old].at = -1;
    if (fetch_again(r, at, r->b[old].data, len)) return -1;
    r->b[old].at = at, r->b[old].len = len, r->b[old].used = ++r->tick;
    *slot = old;
    return 0;
}

static int read_remote(void *ud, uint64_t off, void *dst, size_t len) {
    remote *r = ud;
    unsigned char *out = dst;
    while (len) {
        size_t i, skip = (size_t)(off % BLOCK);
        if (read_block(r, (int64_t)(off - skip), &i) || skip >= r->b[i].len) return -1;
        size_t n = r->b[i].len - skip < len ? r->b[i].len - skip : len;
        memcpy(out, r->b[i].data + skip, n);
        out += n, off += n, len -= n;
    }
    return 0;
}

static int remote_begin(remote *r, const inst_source *src) {
    memset(r, 0, sizeof *r);
    r->src = src;
    for (int i = 0; i < BLOCKS; i++) r->b[i].at = -1;
    return (r->direct = calloc(1, 4096)) ? 0 : -1;
}

static void remote_end(remote *r) {
    if (r->direct) memset(r->direct, 0, 4096), free(r->direct);
    for (int i = 0; i < BLOCKS; i++) free(r->b[i].data);
}

int instcheck_sums(const inst_source *src, const char *direct, int64_t size, unsigned char **table, size_t *len) {
    uint64_t at, bytes;
    int end = PKG_END_FAILED, bad = 1;
    *table = NULL, *len = 0;
    if (src->local) {
        int fd = open(src->link, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) return -1;
        end = pkg_read_end(pkg_read_fd, &fd, (uint64_t)size, &at, &bytes);
        if (end == PKG_END_SUMS && (*table = malloc((size_t)bytes))) bad = pkg_read_fd(&fd, at, *table, (size_t)bytes);
        close(fd);
    } else {
        remote r;
        char name[256] = "", err[300] = "";
        int ready = !remote_begin(&r, src);
        if (ready && direct) snprintf(r.direct, 4096, "%s", direct), r.size = size;
        else if (ready) ready = !stream_resolve(src, r.direct, 4096, name, sizeof name, &r.size, err, sizeof err) && r.size == size;
        if (ready) end = pkg_read_end(read_remote, &r, (uint64_t)size, &at, &bytes);
        if (end == PKG_END_SUMS && (*table = malloc((size_t)bytes))) bad = fetch_again(&r, (int64_t)at, *table, (size_t)bytes);
        remote_end(&r);
    }
    if (end != PKG_END_SUMS) return end == PKG_END_FAILED ? -1 : 0;
    if (bad) {
        free(*table);
        *table = NULL;
        return -1;
    }
    *len = (size_t)bytes;
    return 1;
}

// PKG_READ_*, or 1 with a reason when the link does not work.
static int read_package(const inst_source *src, inst_check *out, char *err, size_t errlen) {
    if (src->local) {
        struct stat st;
        if (stat(src->link, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            snprintf(err, errlen, "the package file is missing or empty");
            return 1;
        }
        out->size = st.st_size;
        return pkg_read_meta(src->link, &out->meta);
    }
    remote r;
    int rc = 1;
    if (!remote_begin(&r, src) && !stream_resolve(src, r.direct, 4096, out->name, sizeof out->name, &r.size, err, errlen)) {
        out->size = r.size;
        rc = pkg_read_meta_from(read_remote, &r, (uint64_t)r.size, &out->meta);
        uint64_t at, len;
        if (!rc && out->meta.outer) out->end = pkg_read_end(read_remote, &r, (uint64_t)r.size, &at, &len);
    }
    remote_end(&r);
    return rc;
}

// ---------- what to ask ----------

static void ask(inst_check *c, const char *code, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void ask(inst_check *c, const char *code, const char *fmt, ...) {
    for (int i = 0; i < c->nq; i++)
        if (!strcmp(c->q[i].code, code)) return;
    if (c->nq >= (int)(sizeof c->q / sizeof *c->q)) return;
    snprintf(c->q[c->nq].code, sizeof c->q[0].code, "%s", code);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(c->q[c->nq].text, sizeof c->q[0].text, fmt, ap);
    va_end(ap);
    c->nq++;
}

static void refuse(inst_check *c, const char *code, const char *text) {
    snprintf(c->refuse_code, sizeof c->refuse_code, "%s", code);
    snprintf(c->refuse_text, sizeof c->refuse_text, "%s", text);
}

static const char *kind_word(int kind) { return kind == PKG_BASE ? "base" : kind == PKG_PATCH ? "patch" : kind == PKG_DLC ? "dlc" : ""; }

static void ask_unknown(inst_check *c) { ask(c, "unknown_installed", "Debrid Manager could not check whether this is installed."); }

static void judge(inst_check *c, int (*base_waiting)(const char *title_id)) {
    const pkg_meta *m = &c->meta;
    installed_info own;
    if (m->kind == PKG_UNKNOWN) {
        ask(c, "unreadable", "This package could not be checked. Install anyway?");
        return;
    }
    c->was_installed = installed_detail(m->title_id, kind_word(m->kind), m->content_id, &own);
    snprintf(c->installed_version, sizeof c->installed_version, "%s", own.version);
    if (m->kind != PKG_BASE && !(base_waiting && base_waiting(m->title_id))) {
        installed_info base;
        int st = installed_detail(m->title_id, "base", "", &base);
        if (st == INST_NO) {
            refuse(c, "base_missing", "Install the base game first.");
            return;
        }
        if (st == INST_UNKNOWN) ask_unknown(c);
    }
    if (c->was_installed == INST_UNKNOWN) ask_unknown(c);
    if (c->was_installed != INST_YES) return;
    int v = ver_cmp(m->app_ver, own.version);
    if (v == 0) ask(c, "already_installed", "This version is already installed. The PS5 removes the installed copy first.");
    else if (v == 2) ask(c, "already_installed", "This is already installed. The PS5 removes the installed copy first."); // no version to compare
    else if (v < 0) ask(c, "older", "Version %s is installed. This package is the older version %s.", own.version, m->app_ver);
    else if (m->kind == PKG_BASE) ask(c, "replaces", "Version %s is installed. This full game, version %s, replaces it.", own.version, m->app_ver);
}

int instcheck_run(const inst_source *src, int (*base_waiting)(const char *title_id), inst_check *out, char *err, size_t errlen) {
    memset(out, 0, sizeof *out);
    out->was_installed = INST_UNKNOWN;
    out->end = PKG_END_ZIP;
    int rc = read_package(src, out, err, errlen);
    if (rc == 1) return -1;
    if (rc == PKG_NOT_A_PACKAGE || out->meta.full_size > out->size) { // something else, or the first part of a split one
        refuse(out, "not_a_package", "This file is not a whole package.");
        return 0;
    }
    if (!rc) judge(out, base_waiting);
    if (out->refuse_code[0]) return 0;
    if (rc || out->end == PKG_END_FAILED) ask(out, "unreadable", "This package could not be checked. Install anyway?");
    if (out->end == PKG_END_NONE) ask(out, "incomplete", PKG_END_CUT " Install anyway?");
    // About its size, and what the console keeps free while it writes. It may install to another drive, so this only asks.
    long long have = plat_free_space("/user");
    double need = (double)out->size * 1.2;
    if (have >= 0 && (double)have < need)
        ask(out, "space", "About %.1f GB is needed and %.1f GB is free on the console. It can still fit if the PS5 installs to another drive.",
            need / 1e9, (double)have / 1e9);
    return 0;
}

void instcheck_json(const inst_check *c, sbuf *out) {
    sb_puts(out, "\"title\":");
    sb_json_str(out, c->meta.title_name);
    sb_puts(out, ",\"title_id\":");
    sb_json_str(out, c->meta.title_id);
    sb_printf(out, ",\"kind\":\"%s\",\"size\":%lld,\"package_version\":", kind_word(c->meta.kind), c->size);
    sb_json_str(out, c->meta.app_ver);
    sb_puts(out, ",\"installed_version\":");
    sb_json_str(out, c->installed_version);
    sb_puts(out, ",\"refuse\":");
    if (c->refuse_code[0]) {
        sb_printf(out, "{\"code\":\"%s\",\"text\":", c->refuse_code);
        sb_json_str(out, c->refuse_text);
        sb_puts(out, "}");
    } else sb_puts(out, "null");
    sb_puts(out, ",\"questions\":[");
    for (int i = 0; i < c->nq; i++) {
        sb_printf(out, "%s{\"code\":\"%s\",\"text\":", i ? "," : "", c->q[i].code);
        sb_json_str(out, c->q[i].text);
        sb_puts(out, "}");
    }
    sb_puts(out, "]");
}
