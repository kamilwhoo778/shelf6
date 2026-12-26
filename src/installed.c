// What is installed on the console, read from the console's own records, read-only. This is what lets the service tell,
// without ShadowMountPlus (SMP), that a package it handed to the console really is installed, that a download is
// installed already, and what a .pkg file is (title, kind, version).
//
// Written from the public descriptions of the formats and paths (the PS5's app database, the folders the system installs
// into, the package header and its param.sfo); no third-party code. Nothing here writes anywhere.
//
// Sources, in the order they are asked:
//   base   the system's app database (/system_data/priv/mms/app.db, table tbl_contentinfo, one row per title: titleId,
//          contentId, metaDataPath) says where the title's package is; the installed package is <that folder>/app.pkg,
//          also found at /user/app/<TITLE_ID>/app.pkg and on the extended drives. Its header says which edition and
//          version it is.
//   patch  /user/patch/<TITLE_ID>/patch.pkg (and the extended drives): the installed patch package; its header says
//          its content id and version.
//   DLC    /user/addcont/<TITLE_ID>/<label>/ where the label is the last part of the DLC's content id.
// Without a readable database the base is found from the files alone. A source that is not there (no folder at all,
// an unreadable database, a layout this firmware does not have) answers "unknown", never "not installed".
#include "app.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define APP_DB_PATH "/system_data/priv/mms/app.db"

// ---------- where things are (the host tests move them) ----------

static const char *user_root(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TEST_USER");
    if (e && e[0]) return e;
#endif
    return "/user";
}

static const char *mnt_root(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TEST_MNT");
    if (e && e[0]) return e;
#endif
    return "/mnt";
}

static const char *app_db_path(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TEST_APP_DB");
    if (e && e[0]) return e;
#endif
    return APP_DB_PATH;
}

// The folders a kind of content is installed to: the console's own, then the extended drives'.
static int content_roots(const char *what, char out[5][600]) {
    int n = 0;
    snprintf(out[n++], 600, "%s/%s", user_root(), what);
    static const char *const drives[] = {"ext0", "ext1"};
    for (int i = 0; i < 2; i++) {
        snprintf(out[n++], 600, "%s/%s/user/%s", mnt_root(), drives[i], what);
        snprintf(out[n++], 600, "%s/%s/ps5/user/%s", mnt_root(), drives[i], what);
    }
    return n;
}

static int title_id_ok(const char *t) { // PPSA01234 or CUSA01234
    if (!t || strlen(t) != 9) return 0;
    for (int i = 0; i < 4; i++)
        if (t[i] < 'A' || t[i] > 'Z') return 0;
    for (int i = 4; i < 9; i++)
        if (t[i] < '0' || t[i] > '9') return 0;
    return 1;
}

// ---------- the package header and its param.sfo ----------
//
// Written from the public description of the package container and of param.sfo; no third-party code.
//
// A package starts with a header (big-endian integers) holding a content id, a content type, flags and the place of an
// entry table; the entry with id 0x1000 is the package's param.sfo. PS5 files can wrap that header in an outer container
// that says where the inner header starts, and every offset in the package is then relative to the inner header.
// param.sfo (little-endian) is a table of keys and values. Everything read is checked against the file's size first;
// anything out of range makes the whole read fail, and a failed read gives no information at all.

enum {
    PKG_MAGIC = 0x7F434E54u,      // 0x7F "CNT"
    PKG_WRAPPED_MAGIC = 0x7F464948u,  // outer container: the inner header's position is the u64 at 0x58
    PKG_DELTA_MAGIC = 0x7F4C4948u,    // outer delta container: the position is the u64 at 0x30
    PKG_WRAPPED_POS = 0x58,
    PKG_DELTA_POS = 0x30,
    PKG_ENTRY_PARAM_SFO = 0x1000,
    PKG_HEAD_BYTES = 0x80,        // the part of the header that is read
    PKG_TABLE_ENTRY = 0x20,
    PKG_TABLE_MAX = 8192,         // entries; a table with more is not a package
    PKG_SFO_MAX = 1024 * 1024,
    PKG_SFO_HEAD = 0x14,
    PKG_SFO_ENTRY = 0x10,
    PKG_FULL_SIZE = 0x430, // eight bytes: the size of the whole package
    PKG_FLAGS_PATCH = 0x40100000
};
#define PKG_SIZE_MAX (1ull << 40) // no package is this large: a header that says so is of a kind this does not know

// The package, its size, and where the header being read starts: every offset given to read_span() is relative to that.
// The bytes come from a file here or through a link (instcheck.c).
typedef struct {
    pkg_read_fn read;
    void *ud;
    uint64_t size, origin;
    int no_package; // it was read, and it does not start as a package does
    uint64_t full;  // what the header says the whole package measures, at least; 0 = nothing believable
    int outer;      // the header is in an outer container, as in packages for the PS5
} pkg_reader;

typedef struct {
    uint32_t entry_count, table_pos, content_type, content_flags;
    char content_id[37];
} pkg_head;

typedef struct {
    char title_id[16], title[200], category[16], app_ver[24], content_id[40];
} sfo_values;

static uint16_t get_u16le(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get_u32le(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get_u64le(const uint8_t *p) { return (uint64_t)get_u32le(p) | (uint64_t)get_u32le(p + 4) << 32; }
static uint32_t get_u32be(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3]; }
static uint64_t get_u64be(const uint8_t *p) { return (uint64_t)get_u32be(p) << 32 | get_u32be(p + 4); }

// The one place the package is read: len bytes at off (from the reader's origin) or -1 when they are not all inside it.
static int read_span(const pkg_reader *r, uint64_t off, void *dst, size_t len) {
    if (r->origin > r->size || off > r->size - r->origin || len > r->size - r->origin - off) return -1;
    return r->read(r->ud, r->origin + off, dst, len);
}

int pkg_read_fd(void *ud, uint64_t at, void *dst, size_t len) {
    const int fd = *(const int *)ud;
    uint8_t *out = dst;
    while (len) {
        ssize_t n = pread(fd, out, len, (off_t)at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        out += n;
        at += (uint64_t)n;
        len -= (size_t)n;
    }
    return 0;
}

// Moves the reader to the package header proper: the start of the file, or where an outer container points. *delta says
// it was a delta container. A container inside a container is not followed.
static int find_header(pkg_reader *r, int *delta) {
    uint8_t outer[PKG_WRAPPED_POS + 8];
    *delta = 0;
    r->origin = 0;
    if (read_span(r, 0, outer, 4)) return -1;
    uint32_t magic = get_u32be(outer);
    if (magic == PKG_MAGIC) {
        uint8_t full[8];
        if (!read_span(r, PKG_FULL_SIZE, full, sizeof full) && get_u64be(full) < PKG_SIZE_MAX) r->full = get_u64be(full);
        return 0;
    }
    if (magic != PKG_WRAPPED_MAGIC && magic != PKG_DELTA_MAGIC) {
        r->no_package = 1;
        return -1;
    }
    *delta = magic == PKG_DELTA_MAGIC;
    r->outer = !*delta;
    uint32_t at = *delta ? PKG_DELTA_POS : PKG_WRAPPED_POS;
    if (read_span(r, 0, outer, at + 8)) return -1;
    uint64_t inner = get_u64le(outer + at);
    if (inner < PKG_SIZE_MAX) r->full = inner + PKG_HEAD_BYTES; // after it come its files and a zip (pkgend.c)
    if (inner > r->size || PKG_HEAD_BYTES > r->size - inner) return -1;
    r->origin = inner;
    return 0;
}

static int read_head(const pkg_reader *r, pkg_head *h) {
    uint8_t b[PKG_HEAD_BYTES];
    memset(h, 0, sizeof *h);
    if (read_span(r, 0, b, sizeof b) || get_u32be(b) != PKG_MAGIC) return -1;
    h->entry_count = get_u32be(b + 0x10);
    h->table_pos = get_u32be(b + 0x18);
    h->content_type = get_u32be(b + 0x74);
    h->content_flags = get_u32be(b + 0x78);
    for (int i = 0; i < 36 && b[0x40 + i]; i++) h->content_id[i] = (char)b[0x40 + i];
    return 0;
}

// The entry table: 1 and the entry's position and size when there is one with this id, 0 when there is none, -1 when
// the table does not fit in the file.
static int find_entry(const pkg_reader *r, const pkg_head *h, uint32_t id, uint32_t *pos, uint32_t *size) {
    uint64_t avail = r->size - r->origin;
    if (h->entry_count > PKG_TABLE_MAX || h->table_pos > avail || h->entry_count > (avail - h->table_pos) / PKG_TABLE_ENTRY) return -1;
    for (uint32_t i = 0; i < h->entry_count; i++) {
        uint8_t e[PKG_TABLE_ENTRY];
        if (read_span(r, (uint64_t)h->table_pos + (uint64_t)i * PKG_TABLE_ENTRY, e, sizeof e)) return -1;
        if (get_u32be(e) != id) continue;
        *pos = get_u32be(e + 0x10);
        *size = get_u32be(e + 0x14);
        return 1;
    }
    return 0;
}

// A text value, cut to the room there is and never in the middle of a UTF-8 sequence.
static void put_text(char *dst, size_t room, const uint8_t *src, size_t len) {
    size_t n = 0;
    while (n < len && src[n]) n++;
    if (n > room - 1) {
        n = room - 1;
        while (n && (src[n] & 0xC0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

// The keys this service uses, from a param.sfo held in memory. -1 when its tables do not fit in it.
static int read_sfo(const uint8_t *d, size_t n, sfo_values *v) {
    memset(v, 0, sizeof *v);
    if (n < PKG_SFO_HEAD || memcmp(d, "\0PSF", 4)) return -1;
    uint64_t key_tab = get_u32le(d + 8), data_tab = get_u32le(d + 12), count = get_u32le(d + 16);
    if (key_tab > n || data_tab > n || count > (n - PKG_SFO_HEAD) / PKG_SFO_ENTRY) return -1;
    for (uint64_t i = 0; i < count; i++) {
        const uint8_t *e = d + PKG_SFO_HEAD + i * PKG_SFO_ENTRY;
        uint64_t name = get_u16le(e), len = get_u32le(e + 4), value = get_u32le(e + 12);
        uint32_t format = get_u16le(e + 2);
        if (name >= n - key_tab || value > n - data_tab || len > n - data_tab - value) return -1;
        const uint8_t *key = d + key_tab + name;
        if (!memchr(key, 0, n - key_tab - name)) return -1; // an unterminated key
        if (format != 0x0004 && format != 0x0204) continue;   // only text is wanted
        const uint8_t *text = d + data_tab + value;
        const char *k = (const char *)key;
        if (!strcmp(k, "TITLE_ID")) put_text(v->title_id, sizeof v->title_id, text, len);
        else if (!strcmp(k, "TITLE")) put_text(v->title, sizeof v->title, text, len);
        else if (!strcmp(k, "CATEGORY")) put_text(v->category, sizeof v->category, text, len);
        else if (!strcmp(k, "APP_VER")) put_text(v->app_ver, sizeof v->app_ver, text, len);
        else if (!strcmp(k, "CONTENT_ID")) put_text(v->content_id, sizeof v->content_id, text, len);
    }
    return 0;
}

// What the param.sfo category says, PKG_UNKNOWN for one that is not recognised.
static int kind_of_category(const char *c) {
    static const struct { const char *name; int kind; } known[] = {
        {"gd", PKG_BASE}, {"gde", PKG_BASE}, {"gdc", PKG_BASE}, {"gdp", PKG_BASE},
        {"gp", PKG_PATCH}, {"gpd", PKG_PATCH}, {"ps5dp", PKG_PATCH}, {"ac", PKG_DLC},
    };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (!strcmp(c, known[i].name)) return known[i].kind;
    return PKG_UNKNOWN;
}

// What the header says when there is no usable category: a patch marker (flag bits, or a delta container) first, then
// the content type.
static int kind_of_header(const pkg_head *h, int delta) {
    if (delta || (h->content_flags & PKG_FLAGS_PATCH)) return PKG_PATCH;
    switch (h->content_type) {
    case 0x1A: case 0x20: case 0x26: return PKG_BASE;
    case 0x1B: case 0x1C: case 0x21: return PKG_DLC;
    default: return PKG_UNKNOWN;
    }
}

static int content_id_ok(const char *s) {
    if (!*s) return 0;
    for (; *s; s++)
        if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
    return 1;
}

static int read_meta(pkg_reader *r, pkg_meta *m) {
    int delta;
    pkg_head h;
    sfo_values v;
    memset(&v, 0, sizeof v);
    if (find_header(r, &delta) || read_head(r, &h)) return -1;
    uint32_t pos = 0, size = 0;
    int has_sfo = find_entry(r, &h, PKG_ENTRY_PARAM_SFO, &pos, &size);
    if (has_sfo < 0) return -1;
    if (has_sfo) {
        if (size < PKG_SFO_HEAD || size > PKG_SFO_MAX) return -1;
        uint8_t *buf = malloc(size);
        if (!buf) return -1;
        int bad = read_span(r, pos, buf, size) || read_sfo(buf, size, &v);
        free(buf);
        if (bad) return -1;
    }
    // The package's own content id is the one in its header; param.sfo's is the fallback.
    const char *cid = content_id_ok(h.content_id) ? h.content_id : content_id_ok(v.content_id) ? v.content_id : "";
    snprintf(m->content_id, sizeof m->content_id, "%s", cid);
    // The title id: param.sfo's, or the nine characters after the first '-' of the content id.
    const char *dash = strchr(cid, '-');
    char derived[10] = "";
    if (dash && strlen(dash + 1) >= 9) snprintf(derived, sizeof derived, "%.9s", dash + 1);
    if (title_id_ok(v.title_id)) snprintf(m->title_id, sizeof m->title_id, "%s", v.title_id);
    else if (title_id_ok(derived)) snprintf(m->title_id, sizeof m->title_id, "%s", derived);
    else return -1;
    snprintf(m->title_name, sizeof m->title_name, "%s", v.title);
    snprintf(m->category, sizeof m->category, "%s", v.category);
    snprintf(m->app_ver, sizeof m->app_ver, "%s", v.app_ver);
    m->kind = kind_of_category(v.category);
    if (m->kind == PKG_UNKNOWN) m->kind = kind_of_header(&h, delta);
    return 0;
}

int pkg_read_meta_from(pkg_read_fn fn, void *ud, uint64_t size, pkg_meta *m) {
    memset(m, 0, sizeof *m);
    pkg_reader r = {fn, ud, size, 0, 0, 0, 0};
    const int bad = read_meta(&r, m);
    if (bad) memset(m, 0, sizeof *m);
    m->full_size = (long long)r.full;
    m->outer = r.outer;
    if (!bad) return PKG_READ_OK;
    return r.no_package ? PKG_NOT_A_PACKAGE : PKG_READ_FAILED;
}

int pkg_read_meta(const char *path, pkg_meta *m) {
    memset(m, 0, sizeof *m);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    struct stat st;
    int rc = PKG_READ_FAILED;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0) rc = pkg_read_meta_from(pkg_read_fd, &fd, (uint64_t)st.st_size, m);
    close(fd);
    return rc;
}

// ---------- the app database ----------

// 1 and the folder of the title's metadata when the database has a row for it, 0 when it has none, -1 when it cannot be
// read (missing, locked for long, another layout). Opened read-only for each question and closed again.
static int appdb_lookup(const char *title_id, char *meta, size_t mlen) {
    meta[0] = 0;
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(app_db_path(), &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 1500);
    sqlite3_stmt *st = NULL;
    int rc = -1;
    if (sqlite3_prepare_v2(db, "SELECT metaDataPath FROM tbl_contentinfo WHERE titleId = ?1 LIMIT 1;", -1, &st, NULL) == SQLITE_OK &&
        sqlite3_bind_text(st, 1, title_id, -1, SQLITE_STATIC) == SQLITE_OK) {
        for (int tries = 0; tries < 5; tries++) {
            int s = sqlite3_step(st);
            if (s == SQLITE_ROW) {
                const unsigned char *t = sqlite3_column_text(st, 0);
                snprintf(meta, mlen, "%s", t ? (const char *)t : "");
                rc = 1;
                break;
            }
            if (s == SQLITE_DONE) {
                rc = 0;
                break;
            }
            if (s != SQLITE_BUSY && s != SQLITE_LOCKED) break;
            sqlite3_reset(st);
            usleep(200000);
        }
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return rc;
}

// ---------- the answer ----------

static int is_reg(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISREG(st.st_mode) && st.st_size > 0;
}

static int is_dir(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISDIR(st.st_mode);
}

static void say(char *src, size_t len, const char *text) {
    if (src && len) snprintf(src, len, "%s", text);
}

// The installed package of a title: where it is (app.pkg or patch.pkg), -1 when there is none.
static int find_package(const char *what, const char *file, const char *title_id, const char *db_folder, char *out, size_t olen) {
    char roots[5][600];
    int n = content_roots(what, roots);
    if (db_folder && db_folder[0]) {
        size_t l = strlen(db_folder);
        if (db_folder[0] == '/' && !strstr(db_folder, "/../") && l > 8 && !strcmp(db_folder + l - 8, "/sce_sys")) {
            snprintf(out, olen, "%.*s/%s", (int)(l - 8), db_folder, file);
            if (is_reg(out)) return 0;
        }
    }
    for (int i = 0; i < n; i++) {
        snprintf(out, olen, "%s/%s/%s", roots[i], title_id, file);
        if (is_reg(out)) return 0;
    }
    out[0] = 0;
    return -1;
}

// The version a package file says, when it is a readable package of this title (and, when asked, this content id).
static void package_version(const char *path, const char *title_id, const char *content_id, char *version, size_t vlen) {
    pkg_meta m;
    if (pkg_read_meta(path, &m) || strcmp(m.title_id, title_id)) return;
    if (content_id && content_id[0] && strcmp(content_id, m.content_id)) return; // another edition: its version says nothing
    snprintf(version, vlen, "%s", m.app_ver);
}

static long long file_size(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISREG(st.st_mode) ? (long long)st.st_size : 0;
}

// A regular .pkg file in a DLC folder whose header has exactly this content id: its size, 0 when there is none.
static long long dlc_package_size(const char *dir, const char *content_id) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    long long size = 0;
    struct dirent *e;
    while (!size && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcasecmp(e->d_name + l - 4, ".pkg")) continue;
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        pkg_meta m;
        if (file_size(path) > 0 && !pkg_read_meta(path, &m) && !strcmp(m.content_id, content_id)) size = file_size(path);
    }
    closedir(d);
    return size;
}

int installed_detail(const char *title_id, const char *kind, const char *content_id, installed_info *out) {
    memset(out, 0, sizeof *out);
    out->appdb = -2; // not asked
    char *version = out->version, *source = out->source;
    size_t vlen = sizeof out->version, slen = sizeof out->source;
    if (version && vlen) version[0] = 0;
    say(source, slen, "");
    if (!title_id_ok(title_id) || !kind) {
        say(source, slen, "not a title that can be looked up");
        return INST_UNKNOWN;
    }
    char found[800];
    char ver[40] = "";
    if (!strcmp(kind, "patch")) {
        char roots[5][600];
        content_roots("patch", roots);
        if (!find_package("patch", "patch.pkg", title_id, NULL, found, sizeof found)) {
            package_version(found, title_id, content_id, ver, sizeof ver);
            if (version && vlen) snprintf(version, vlen, "%s", ver);
            out->size = file_size(found);
            say(source, slen, "patch.pkg");
            return INST_YES;
        }
        if (!is_dir(roots[0])) {
            say(source, slen, "no patch folder on this console");
            return INST_UNKNOWN;
        }
        say(source, slen, "patch.pkg (none)");
        return INST_NO;
    }
    if (!strcmp(kind, "dlc")) {
        char roots[5][600];
        int n = content_roots("addcont", roots);
        // The content id is PREFIX-TITLEID_00-LABEL: the label names the folder the system installs it to.
        size_t cl = content_id ? strlen(content_id) : 0;
        if (cl < 21 || cl >= 48 || content_id[6] != '-' || strncmp(content_id + 7, title_id, 9) || content_id[16] != '_' || content_id[19] != '-') {
            say(source, slen, "no content id to look for");
            return INST_UNKNOWN;
        }
        const char *label = content_id + 20;
        if (strchr(label, '/') || strstr(label, "..")) return INST_UNKNOWN;
        for (int i = 0; i < n; i++) {
            char dir[1000];
            snprintf(dir, sizeof dir, "%s/%s/%s", roots[i], title_id, label);
            if (!is_dir(dir)) continue;
            DIR *d = opendir(dir);
            int any = 0;
            struct dirent *e;
            while (d && (e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) any = 1;
            if (d) closedir(d);
            if (any) {
                out->size = dlc_package_size(dir, content_id);
                out->pkg_ok = out->size > 0;
                say(source, slen, "addcont folder");
                return INST_YES;
            }
        }
        if (!is_dir(roots[0])) {
            say(source, slen, "no DLC folder on this console");
            return INST_UNKNOWN;
        }
        say(source, slen, "addcont folder (none)");
        return INST_NO;
    }
    // A base game.
    char meta[800];
    int row = appdb_lookup(title_id, meta, sizeof meta);
    out->appdb = row;
    if (!find_package("app", "app.pkg", title_id, row == 1 ? meta : NULL, found, sizeof found)) {
        package_version(found, title_id, content_id, ver, sizeof ver);
        if (version && vlen) snprintf(version, vlen, "%s", ver);
        out->size = file_size(found);
        say(source, slen, row == 1 ? "app.db and app.pkg" : "app.pkg");
        return INST_YES;
    }
    if (row == 0) {
        say(source, slen, "app.db (no row)");
        return INST_NO;
    }
    if (row == 1) {
        say(source, slen, "app.db (registered, but not as an installed package)");
        return INST_UNKNOWN;
    }
    say(source, slen, "app.db could not be read and there is no app.pkg");
    return INST_UNKNOWN;
}

int installed_state(const char *title_id, const char *kind, const char *content_id, char *version, size_t vlen, char *source, size_t slen) {
    installed_info d;
    int st = installed_detail(title_id, kind, content_id, &d);
    if (version && vlen) snprintf(version, vlen, "%s", d.version);
    say(source, slen, d.source);
    return st;
}
