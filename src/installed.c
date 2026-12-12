// What is installed on the console, read from the console's own records, read-only. This is what lets the service tell,
// without ShadowMountPlus (SMP), that a package it installed through shsrv really is installed, that a download is
// installed already, and what a .pkg file is (title, kind, version).
//
// Written from the facts of the formats and paths (the PS5's app database, the folders the system installs into, the
// package header and its param.sfo), not from SMP's code (that is GPL-3.0). Nothing here writes anywhere.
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
#define PKG_HEADER_SIZE 0xA0u
#define PKG_ENTRY_SIZE 0x20u
#define PKG_MAX_ENTRIES 1024u
#define PKG_PARAM_MAX (1024u * 1024u)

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

// ---------- the package header ----------

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p + 4) << 32 | le32(p); }

static int read_at(int fd, uint64_t off, void *buf, size_t n) {
    uint8_t *b = buf;
    while (n) {
        ssize_t r = pread(fd, b, n, (off_t)off);
        if (r <= 0) return -1;
        b += r, off += (uint64_t)r, n -= (size_t)r;
    }
    return 0;
}

static void copy_str(char *dst, size_t len, const uint8_t *src, size_t n) {
    size_t k = 0;
    while (k < n && src[k]) k++;
    if (k >= len) k = len - 1;
    memcpy(dst, src, k);
    dst[k] = 0;
}

// param.sfo: "\0PSF", key table offset, data table offset, entry count; 16-byte entries (key offset u16, format u16,
// length u32, maximum u32, data offset u32); text values are formats 0x0004 and 0x0204.
static void parse_sfo(const uint8_t *d, size_t size, pkg_meta *m) {
    if (size < 20 || memcmp(d, "\0PSF", 4)) return;
    uint32_t key_off = le32(d + 8), val_off = le32(d + 12), count = le32(d + 16);
    if (count > (size - 20) / 16 || key_off >= size || val_off >= size) return;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = d + 20 + (size_t)i * 16;
        size_t key = (size_t)key_off + (size_t)(e[0] | e[1] << 8);
        uint32_t fmt = (uint32_t)(e[2] | e[3] << 8), len = le32(e + 4);
        size_t val = (size_t)val_off + le32(e + 12);
        if (key >= size || val > size || len > size - val || (fmt != 0x0004 && fmt != 0x0204)) continue;
        const uint8_t *kend = memchr(d + key, 0, size - key);
        if (!kend) continue;
        size_t kl = (size_t)(kend - (d + key));
        const char *k = (const char *)d + key;
        if (kl == 8 && !memcmp(k, "TITLE_ID", 8)) copy_str(m->title_id, sizeof m->title_id, d + val, len);
        else if (kl == 5 && !memcmp(k, "TITLE", 5)) copy_str(m->title_name, sizeof m->title_name, d + val, len);
        else if (kl == 8 && !memcmp(k, "CATEGORY", 8)) copy_str(m->category, sizeof m->category, d + val, len);
        else if (kl == 7 && !memcmp(k, "APP_VER", 7)) copy_str(m->app_ver, sizeof m->app_ver, d + val, len);
        else if (kl == 10 && !memcmp(k, "CONTENT_ID", 10)) copy_str(m->content_id, sizeof m->content_id, d + val, len);
    }
}

// Reads a .pkg's header: content id, title id, name, version, and which kind it is. 0 when it was read.
int pkg_read_meta(const char *path, pkg_meta *m) {
    memset(m, 0, sizeof *m);
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    uint8_t h[PKG_HEADER_SIZE];
    int rc = -1;
    uint8_t *sfo = NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < (off_t)PKG_HEADER_SIZE) goto out;
    uint64_t fsize = (uint64_t)st.st_size, base = 0;
    if (read_at(fd, 0, h, sizeof h)) goto out;
    uint32_t magic = be32(h);
    int delta = 0;
    if (magic == 0x7F464948u || magic == 0x7F4C4948u) { // a container around the package
        delta = magic == 0x7F4C4948u;
        base = le64(h + (delta ? 0x30 : 0x58));
        if (base < sizeof h || base > fsize || sizeof h > fsize - base || read_at(fd, base, h, sizeof h) || be32(h) != 0x7F434E54u) goto out;
    } else if (magic != 0x7F434E54u) goto out;
    copy_str(m->content_id, sizeof m->content_id, h + 0x40, 36);
    uint32_t content_type = be32(h + 0x74), flags = be32(h + 0x78);
    uint32_t count = be32(h + 0x10), table = be32(h + 0x18);
    if (!m->content_id[0] || count == 0 || count > PKG_MAX_ENTRIES || table > fsize - base ||
        (uint64_t)count > (fsize - base - table) / PKG_ENTRY_SIZE) goto out;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t e[PKG_ENTRY_SIZE];
        if (read_at(fd, base + table + (uint64_t)i * PKG_ENTRY_SIZE, e, sizeof e)) goto out;
        if (be32(e) != 0x1000u) continue; // param.sfo
        uint32_t off = be32(e + 0x10), len = be32(e + 0x14);
        if (!len || len > PKG_PARAM_MAX || off > fsize - base || len > fsize - base - off) goto out;
        sfo = malloc(len);
        if (!sfo || read_at(fd, base + off, sfo, len)) goto out;
        parse_sfo(sfo, len, m);
        break;
    }
    if (!m->title_id[0] && strlen(m->content_id) >= 16 && m->content_id[6] == '-') snprintf(m->title_id, sizeof m->title_id, "%.9s", m->content_id + 7);
    if (!title_id_ok(m->title_id)) goto out;
    // The kind: the category in param.sfo, else what the header says.
    const char *c = m->category;
    if (!strcasecmp(c, "gd") || !strcasecmp(c, "gde") || !strcasecmp(c, "gdc") || !strcasecmp(c, "gdp")) m->kind = PKG_BASE;
    else if (!strcasecmp(c, "gp") || !strcasecmp(c, "gpd") || !strcasecmp(c, "ps5dp")) m->kind = PKG_PATCH;
    else if (!strcasecmp(c, "ac") || !strcasecmp(c, "ps5ac") || !strcasecmp(c, "dlc")) m->kind = PKG_DLC;
    else if (content_type == 0x1B || content_type == 0x1C || content_type == 0x21) m->kind = PKG_DLC;
    else if (delta || (flags & 0x40100000u)) m->kind = PKG_PATCH;
    else if (content_type == 0x1A || content_type == 0x20 || content_type == 0x26) m->kind = PKG_BASE;
    rc = 0;
out:
    free(sfo);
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
