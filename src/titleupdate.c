// Title updates. The full-screen title (PPSA83626) cannot replace its own files while it runs, so this service does it:
// it downloads the release's PPSA83626.zip, checks it, unpacks it next to the live folder and, once the title is
// closed, swaps the folders by renaming. A bad or interrupted update must never leave the console without a title.
//
// The folders (all in the homebrew directory, /data/homebrew on the console):
//   PPSA83626                the live title
//   .PPSA83626.staged        the new one, unpacked and checked, waiting for the title to close
//   .PPSA83626.previous      the title that was live before the last update (kept until the next update)
// The steps, each with its way back:
//   1 download     into <app dir>/title-update/: nothing of the title is touched; a failure removes the scratch files
//   2 verify       SHA-256 against the release's .sha256 asset (or its SHA256SUMS), then every entry name, link, size and
//                  the title's own param.json are checked before one byte is unpacked
//   3 stage        unpacked into .PPSA83626.staged with files this service creates itself (never a set-uid mode)
//   4 wait         while title_running() (the title's requests carry its header; one still being answered counts),
//                  at most 30 minutes
//   5 swap         remove the old .previous, rename live -> previous, rename staged -> live, check the live folder.
//                  If staged -> live fails, previous -> live is renamed back and checked. If the check fails, the new
//                  folder goes back to the staged name and previous -> live is renamed back. The live folder is never
//                  deleted: only .previous and the scratch folders are ever removed.
//   6 rescan       ShadowMountPlus is asked to scan again (best effort), then the title is started, but only when it
//                  was open when the update was asked for and was open until the swap (see job.launch)
// A crash during the swap leaves live missing and previous present: at the next start previous is renamed back.
#include "app.h"
#include "kraken.h"

#include <archive.h>
#include <archive_entry.h>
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
#include <unistd.h>

#ifdef __PROSPERO__
typedef struct {
    uint32_t structsize, user_id, app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} app_launch_ctx_t;
int sceUserServiceInitialize(void *);
int sceUserServiceGetForegroundUser(uint32_t *user_id);
int sceSystemServiceLaunchApp(const char *title_id, char **argv, app_launch_ctx_t *ctx);
#endif

#define TITLE_ZIP APP_TITLE_ID ".zip"
#define MAX_ZIP_BYTES (2ll << 30)      // the package as downloaded
#define MAX_UNPACKED_BYTES (4ll << 30) // everything in it, unpacked
#define MAX_ENTRIES 20000
#define MAX_PARAM_BYTES (64 * 1024)
#define WAIT_FOR_TITLE_MS (30ll * 60 * 1000)
#define RELAUNCH_WITHIN_MS (60ll * 1000) // the title is started again only if it was open this recently at the swap

// ---------- where things are ----------

static char g_brew[512], g_live[600], g_staged[600], g_previous[600], g_work[600];
static pthread_once_t g_paths_once = PTHREAD_ONCE_INIT;

static void init_paths(void) {
    const char *dir = NULL;
#ifndef __PROSPERO__
    dir = getenv("DEBRID_HOMEBREW_DIR"); // host tests: a folder of their own, never the console's
#endif
    if (dir && *dir) snprintf(g_brew, sizeof g_brew, "%s", dir);
#ifdef __PROSPERO__
    else snprintf(g_brew, sizeof g_brew, "/data/homebrew");
#else
    else snprintf(g_brew, sizeof g_brew, "%s/homebrew", plat_app_dir());
#endif
    snprintf(g_live, sizeof g_live, "%s/" APP_TITLE_ID, g_brew);
    snprintf(g_staged, sizeof g_staged, "%s/." APP_TITLE_ID ".staged", g_brew);
    snprintf(g_previous, sizeof g_previous, "%s/." APP_TITLE_ID ".previous", g_brew);
    snprintf(g_work, sizeof g_work, "%s/title-update", plat_app_dir());
}

static void paths(void) { pthread_once(&g_paths_once, init_paths); }

// Host tests make a step fail by creating the file named in an environment variable. Never on the console.
static int test_hook(const char *env) {
#ifdef __PROSPERO__
    (void)env;
    return 0;
#else
    const char *f = getenv(env);
    return f && *f && access(f, F_OK) == 0;
#endif
}

static long long relaunch_within_ms(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TITLE_RELAUNCH_MS"); // host tests do not wait a minute
    if (e && atoll(e) > 0) return atoll(e);
#endif
    return RELAUNCH_WITHIN_MS;
}

static long long wait_limit_ms(void) {
#ifndef __PROSPERO__
    const char *e = getenv("DEBRID_TITLE_WAIT_MS"); // host tests do not wait half an hour
    if (e && atoll(e) > 0) return atoll(e);
#endif
    return WAIT_FOR_TITLE_MS;
}

// ---------- file helpers ----------

static int exists(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}

// What the console executes: the title's eboot.bin and its modules. A FreeBSD exec refuses a file without an execute bit
// even for root, and a package made without one (the build leaves eboot.bin at 0644) would install a title that will not
// start, so these are always 0755; any other file keeps the archive's own choice (see the extraction below).
static int console_executable(const char *rel) {
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    size_t n = strlen(base);
    if (!strcasecmp(base, "eboot.bin")) return 1;
    static const char *const ext[] = {".prx", ".sprx", ".elf", ".self"};
    for (size_t i = 0; i < sizeof ext / sizeof ext[0]; i++) {
        size_t m = strlen(ext[i]);
        if (n >= m && !strcasecmp(base + n - m, ext[i])) return 1;
    }
    return 0;
}

static int is_dir(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

// Removes what is below path: links are removed, never followed, and nothing on another device is entered.
static void rm_inner(const char *path, dev_t dev, int depth) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode) || depth > 40) { // links are removed, never followed
        unlink(path);
        return;
    }
    if (st.st_dev != dev) return; // another drive mounted below: not ours to empty
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char child[1400];
            snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            rm_inner(child, dev, depth + 1);
        }
        closedir(d);
    }
    rmdir(path);
}

// Removes one of the three folders this file may remove: the scratch folder, .staged and .previous. Nothing else,
// and never the live folder: any other path is refused.
static int remove_tree(const char *path) {
    paths();
    if (strcmp(path, g_work) && strcmp(path, g_staged) && strcmp(path, g_previous)) {
        plat_log("title update: refused to remove %s", path);
        return -1;
    }
    struct stat st;
    if (lstat(path, &st) == 0) rm_inner(path, st.st_dev, 0);
    return exists(path) ? -1 : 0;
}

static int read_small(const char *path, char *out, size_t cap) { // a text file of at most cap-1 bytes
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(out, 1, cap - 1, f);
    int extra = fgetc(f) != EOF;
    fclose(f);
    out[n] = 0;
    return extra ? -1 : 0;
}

// "02.001.000" -> "2.1.0" (what people see). out is "" when the text is not a version.
static void display_version(const char *content, char *out, size_t len) {
    out[0] = 0;
    unsigned a = 0, b = 0, c = 0;
    int n = sscanf(content, "%u.%u.%u", &a, &b, &c);
    if (n >= 1) snprintf(out, len, "%u.%u.%u", a, b, c);
}

// Does dir hold a title: eboot.bin (a non-empty file) and sce_sys/param.json naming PPSA83626? The contentVersion is
// copied to version when given. 0 when it does; otherwise err says what is wrong.
static int check_title_dir(const char *dir, char *version, size_t vlen, char *err, size_t elen) {
    char path[700], text[MAX_PARAM_BYTES + 1], id[64] = "", ver[64] = "";
    struct stat st;
    snprintf(path, sizeof path, "%s/eboot.bin", dir);
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        snprintf(err, elen, "eboot.bin is missing");
        return -1;
    }
    snprintf(path, sizeof path, "%s/sce_sys/param.json", dir);
    if (read_small(path, text, sizeof text)) {
        snprintf(err, elen, "sce_sys/param.json is missing or unreadable");
        return -1;
    }
    json_string(json_find(text, "titleId"), id, sizeof id);
    json_string(json_find(text, "contentVersion"), ver, sizeof ver);
    if (strcmp(id, APP_TITLE_ID)) {
        snprintf(err, elen, "it is for %s, not " APP_TITLE_ID, id[0] ? id : "no title");
        return -1;
    }
    if (version && vlen) snprintf(version, vlen, "%s", ver);
    return 0;
}

// ---------- the job's state ----------

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER; // the fields below
static pthread_mutex_t g_fs_lock = PTHREAD_MUTEX_INITIALIZER; // the folders: held while they are swapped or read
static int g_running;
static char g_phase[32] = "idle", g_error[400], g_warning[300], g_version[40];
static long long g_done, g_total;

static void set_phase(const char *phase, long long done, long long total) {
    pthread_mutex_lock(&g_lock);
    snprintf(g_phase, sizeof g_phase, "%s", phase);
    g_done = done;
    g_total = total;
    pthread_mutex_unlock(&g_lock);
}

static void set_progress(long long done, long long total) {
    pthread_mutex_lock(&g_lock);
    g_done = done;
    g_total = total;
    pthread_mutex_unlock(&g_lock);
}

static int say(char *err, size_t elen, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static int say(char *err, size_t elen, const char *fmt, ...) { // fills err, returns -1
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, elen, fmt, ap);
    va_end(ap);
    return -1;
}

// ---------- downloading ----------

typedef struct {
    FILE *f;
    sbuf *sb; // when set, the answer goes here instead (at most cap bytes)
    long long got, cap;
    int too_big;
    CURL *c; // the transfer, to tell a redirect's own little page (not kept) from the file
} sink;

static size_t sink_write(char *data, size_t size, size_t count, void *arg) {
    sink *s = arg;
    size_t n = size * count;
    long code = 0;
    if (s->c && curl_easy_getinfo(s->c, CURLINFO_RESPONSE_CODE, &code) == CURLE_OK && code >= 300 && code < 400) return n;
    if (s->got + (long long)n > s->cap) {
        s->too_big = 1;
        return 0;
    }
    s->got += (long long)n;
    if (s->sb) return sb_add(s->sb, data, n) ? 0 : n;
    return fwrite(data, 1, n, s->f) == n ? n : 0;
}

static int sink_progress(void *arg, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow) {
    (void)arg, (void)ultotal, (void)ulnow;
    if (httpd_stopped()) return 1;
    pthread_mutex_lock(&g_lock);
    g_done = dlnow;
    if (dltotal > 0) g_total = dltotal;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

// url starts with scheme and names domain or a subdomain of it as its host.
static int on_domain(const char *url, const char *scheme, const char *domain) {
    char host[256];
    if (!url || strncmp(url, scheme, strlen(scheme))) return 0;
    net_host_of(url, host, sizeof host);
    size_t n = strlen(host), d = strlen(domain);
    if (n == d && !strcmp(host, domain)) return 1;
    return n > d && host[n - d - 1] == '.' && !strcmp(host + n - d, domain);
}

// The release's files are fetched from gitlab.com only: https, and that host or a subdomain of it. The same goes for
// every address a redirect sends the download on to (see perform_hops).
static int gitlab_only(const char *url) { return on_domain(url, "https://", "gitlab.com"); }

// On the console only GitLab's own addresses are fetched from; the host tests use a local server, except with
// DEBRID_TEST_GITLAB_ONLY set, which applies the console's rule so that the tests can see an address being refused.
// Its value 1 means gitlab.com over https; any other value is a host name that stands in for gitlab.com over plain
// http (the local mock cannot do TLS), so that a redirect on to another name can be seen being refused.
static int url_allowed(const char *url) {
#ifdef __PROSPERO__
    return gitlab_only(url);
#else
    const char *only = getenv("DEBRID_TEST_GITLAB_ONLY");
    if (only) return strcmp(only, "1") ? on_domain(url, "http://", only) : gitlab_only(url);
    return url && *url;
#endif
}

#define MAX_HOPS 5 // redirects followed from a release asset's address (GitLab's makes one, to the file's upload)

// A handle for GETting an address. Redirects are not followed by libcurl, which would go on to any https address:
// perform_hops() follows them, and looks at every address on the way.
static CURL *open_get(void) {
    CURL *c = curl_easy_init();
    if (!c) return NULL;
    net_apply(c);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "identity");
    return c;
}

// Performs the request set up on c for url and follows its redirects by hand, up to MAX_HOPS: every address, the
// first and each one it is sent on to, has to pass url_allowed(), so that a release asset cannot lead the download to
// another host. 0 when the final answer is a success; otherwise why says in plain words what went wrong.
static int perform_hops(CURL *c, const char *url, char *why, size_t wlen) {
    char next[1024];
    if (!url_allowed(url)) return say(why, wlen, "the release points to an address that is not allowed");
    snprintf(next, sizeof next, "%s", url);
    for (int hops = 0;; hops++) {
        curl_easy_setopt(c, CURLOPT_URL, next);
        CURLcode rc = (CURLcode)net_doh_perform(c, next);
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        if (rc != CURLE_OK) {
            if (code) return say(why, wlen, "the server answered HTTP %ld", code);
            return say(why, wlen, "%s", curl_easy_strerror(rc));
        }
        if (code < 300 || code >= 400) return 0;
        char *to = NULL;
        if (code == 300 || code == 304 || code == 305 || curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &to) != CURLE_OK || !to || !*to)
            return say(why, wlen, "the server answered HTTP %ld", code);
        if (hops >= MAX_HOPS) return say(why, wlen, "the release's file is sent on too many times");
        if (strlen(to) >= sizeof next || !url_allowed(to))
            return say(why, wlen, "the release's file is sent on to an address that is not allowed");
        snprintf(next, sizeof next, "%s", to);
    }
}

// GETs url (following redirects, each one checked) into a file or an sbuf. 0 ok; otherwise err says why.
static int fetch(const char *url, FILE *f, sbuf *sb, long long cap, int track, char *err, size_t elen) {
    CURL *c = open_get();
    if (!c) return say(err, elen, "out of memory");
    sink s = {f, sb, 0, cap, 0, c};
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, sink_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    if (track) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, sink_progress);
    }
    char why[200] = "";
    int rc = perform_hops(c, url, why, sizeof why);
    curl_easy_cleanup(c);
    if (s.too_big) return say(err, elen, "the title package is larger than the allowed size");
    return rc ? say(err, elen, "%s", why) : 0;
}

// The size of the file at url as its server says it (a HEAD request that follows the redirects, each one checked): 0
// when it does not. GitLab's release data has no sizes, and the download wants to know the size to check the free
// space before it starts.
static long long remote_size(const char *url) {
    CURL *c = open_get();
    if (!c) return 0;
    curl_off_t len = -1;
    char why[200];
    curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    if (!perform_hops(c, url, why, sizeof why)) curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
    curl_easy_cleanup(c);
    return len > 0 ? (long long)len : 0;
}

// ---------- reading the package ----------

typedef struct {
    int extract;        // 0: only look; 1: unpack into dest
    const char *dest;
    long long declared; // total of the sizes the entries say they have
    long long written;  // bytes actually unpacked (counted, whatever the sizes said)
    long long total;    // for the progress: what the first pass declared
    int entries, have_eboot, have_param;
    char param[MAX_PARAM_BYTES + 1];
    size_t param_len;
} walk;

// The entry's name below PPSA83626/ (rel, "" for the folder itself), or why it is refused. 0 ok.
static int entry_rel(const char *name, char *rel, size_t rlen, char *err, size_t elen) {
    if (!name || !*name) return say(err, elen, "The title package has an entry without a name.");
    if (name[0] == '/' || strchr(name, '\\') || strlen(name) > 600)
        return say(err, elen, "The title package has an unsafe file name (%.80s).", name);
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (*p < 0x20 || *p == 0x7f) return say(err, elen, "The title package has an unsafe file name.");
    // every part between slashes: not empty, not "." and not ".."
    const char *part = name;
    for (const char *p = name;; p++) {
        if (*p == '/' || !*p) {
            size_t n = (size_t)(p - part);
            int last = !*p;
            if ((n == 0 && !last) || (n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.'))
                return say(err, elen, "The title package has an unsafe file name (%.80s).", name);
            if (last) break;
            part = p + 1;
        }
    }
    size_t root = strlen(APP_TITLE_ID);
    if (strncmp(name, APP_TITLE_ID, root) || (name[root] && name[root] != '/'))
        return say(err, elen, "The title package has files outside the " APP_TITLE_ID " folder (%.80s).", name);
    const char *r = name[root] ? name + root + 1 : "";
    snprintf(rel, rlen, "%s", r);
    size_t n = strlen(rel);
    if (n && rel[n - 1] == '/') rel[n - 1] = 0;
    return 0;
}

static int make_parents(const char *file) { // the folders above file (a path inside the staged folder)
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s", file);
    char *slash = strrchr(tmp, '/');
    if (!slash) return 0;
    *slash = 0;
    if (is_dir(tmp)) return 0;
    for (char *p = tmp + strlen(g_staged) + 1; *p; p++) { // below the staged folder only
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0755) && errno != EEXIST) return -1;
        *p = '/';
    }
    return mkdir(tmp, 0755) && errno != EEXIST ? -1 : 0;
}

static int write_all(int fd, const void *data, size_t len) {
    const char *p = data;
    while (len) {
        ssize_t n = write(fd, p, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

// Goes through the zip once. Scanning refuses what must not be unpacked; unpacking writes the files itself, so what
// the zip says about owners and modes is never applied. 0 ok, otherwise err says why.
static int walk_zip(const char *zip, walk *w, char *err, size_t elen) {
    struct archive *a = archive_read_new();
    if (!a) return say(err, elen, "Out of memory.");
    archive_read_support_format_zip(a);
    if (archive_read_open_filename(a, zip, 256 * 1024) != ARCHIVE_OK) {
        say(err, elen, "The title package could not be read (%s).", archive_error_string(a) ? archive_error_string(a) : "damaged");
        archive_read_free(a);
        return -1;
    }
    int rc = 0;
    for (;;) {
        struct archive_entry *e;
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            rc = say(err, elen, "The title package could not be read (%s).", archive_error_string(a) ? archive_error_string(a) : "damaged");
            break;
        }
        if (httpd_stopped()) {
            rc = say(err, elen, "The service is stopping.");
            break;
        }
        if (++w->entries > MAX_ENTRIES) {
            rc = say(err, elen, "The title package has too many files.");
            break;
        }
        const char *name = archive_entry_pathname_utf8(e);
        if (!name) name = archive_entry_pathname(e);
        char rel[700];
        if ((rc = entry_rel(name, rel, sizeof rel, err, elen))) break;
        if (archive_entry_hardlink(e) || archive_entry_symlink(e) || archive_entry_filetype(e) == AE_IFLNK) {
            rc = say(err, elen, "The title package contains links, which are not allowed (%.80s).", name);
            break;
        }
        mode_t type = archive_entry_filetype(e);
        if (type != AE_IFREG && type != AE_IFDIR) {
            rc = say(err, elen, "The title package contains a file of an unsupported kind (%.80s).", name);
            break;
        }
        if (archive_entry_is_encrypted(e)) {
            rc = say(err, elen, "The title package is encrypted.");
            break;
        }
        int dir = type == AE_IFDIR;
        if (!dir && !rel[0]) {
            rc = say(err, elen, "The title package has a file where the " APP_TITLE_ID " folder should be.");
            break;
        }
        long long size = archive_entry_size_is_set(e) ? (long long)archive_entry_size(e) : 0;
        if (size < 0 || w->declared + size > MAX_UNPACKED_BYTES) {
            rc = say(err, elen, "The title package unpacks to more than 4 GiB.");
            break;
        }
        if (!w->extract) w->declared += size;
        if (!dir && !strcmp(rel, "eboot.bin")) w->have_eboot = 1;
        int is_param = !dir && !strcmp(rel, "sce_sys/param.json");
        if (is_param) w->have_param = 1;

        char path[1400] = "";
        int fd = -1;
        if (w->extract && rel[0]) {
            snprintf(path, sizeof path, "%s/%s", w->dest, rel);
            if (dir) {
                if (make_parents(path) || (mkdir(path, 0755) && errno != EEXIST) || !is_dir(path)) {
                    rc = say(err, elen, "Could not create a folder for the title (%s).", strerror(errno));
                    break;
                }
            } else {
                mode_t mode = (console_executable(rel) || (archive_entry_perm(e) & 0111)) ? 0755 : 0644; // never a set-uid or writable-by-all mode
                if (make_parents(path) || (fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode)) < 0) {
                    rc = say(err, elen, "Could not create a file for the title (%s: %s).", rel, strerror(errno));
                    break;
                }
                fchmod(fd, mode); // the umask may have taken some
            }
        }
        if (dir) continue;
        if (!w->extract && !is_param) { // nothing is needed from this file but its name and size
            r = archive_read_data_skip(a);
            if (r < ARCHIVE_WARN) rc = say(err, elen, "The title package could not be read (%s).", archive_error_string(a) ? archive_error_string(a) : "damaged");
            if (rc) break;
            continue;
        }
        for (;;) {
            const void *buf;
            size_t len;
            la_int64_t off;
            r = archive_read_data_block(a, &buf, &len, &off);
            if (r == ARCHIVE_EOF) break;
            if (r < ARCHIVE_WARN) {
                rc = say(err, elen, "The title package could not be read (%s).", archive_error_string(a) ? archive_error_string(a) : "damaged");
                break;
            }
            w->written += (long long)len;
            if (w->written > MAX_UNPACKED_BYTES) {
                rc = say(err, elen, "The title package unpacks to more than 4 GiB.");
                break;
            }
            if (is_param) {
                if (off < 0 || (size_t)off + len > MAX_PARAM_BYTES) {
                    rc = say(err, elen, "The title package's param.json is too large.");
                    break;
                }
                memcpy(w->param + off, buf, len);
                if ((size_t)off + len > w->param_len) w->param_len = (size_t)off + len;
            }
            if (fd >= 0) {
                if (lseek(fd, (off_t)off, SEEK_SET) < 0 || write_all(fd, buf, len)) {
                    rc = say(err, elen, "Could not write the title to the console (%s).", strerror(errno));
                    break;
                }
                set_progress(w->written, w->total > w->written ? w->total : w->written);
            }
        }
        if (fd >= 0) {
            if (!rc && fsync(fd) != 0) rc = say(err, elen, "Could not write the title to the console (%s).", strerror(errno));
            close(fd);
        }
        if (rc) break;
    }
    archive_read_free(a);
    if (!rc) w->param[w->param_len] = 0;
    return rc;
}

// ---------- starting the title ----------

// Starts the title. 0 when the system accepted it. A no-op on the host.
static int launch_title(void) {
#ifdef __PROSPERO__
    app_launch_ctx_t ctx;
    memset(&ctx, 0, sizeof ctx);
    sceUserServiceInitialize(NULL); // already started is fine
    sceUserServiceGetForegroundUser(&ctx.user_id);
    char id[16];
    snprintf(id, sizeof id, "%s", APP_TITLE_ID);
    char *argv[2] = {id, NULL};
    return sceSystemServiceLaunchApp(id, argv, &ctx) >= 0 ? 0 : -1;
#else
    plat_log("title update: (host) the title would be started now");
    return 0;
#endif
}

// ---------- the swap ----------

static int swap_rename(const char *from, const char *to, const char *hook_env) {
    if (hook_env && test_hook(hook_env)) {
        errno = EIO;
        return -1;
    }
    return rename(from, to);
}

// Live -> previous, staged -> live, check live. On any failure the live folder is the one that was live before (or
// absent when there was none and the new one failed, never a bad one). 0 ok; otherwise err says what happened.
static int swap_in(const char *expected, char *err, size_t elen) {
    char why[200] = "";
    int had_live = exists(g_live);
    if (had_live) {
        if (exists(g_previous) && remove_tree(g_previous))
            return say(err, elen, "Could not remove the older previous version (%s). Nothing was changed.", strerror(errno));
        if (swap_rename(g_live, g_previous, "DEBRID_TEST_TITLE_FAIL_MOVE_LIVE"))
            return say(err, elen, "Could not move the current title aside (%s). Nothing was changed.", strerror(errno));
    }
    if (swap_rename(g_staged, g_live, "DEBRID_TEST_TITLE_FAIL_MOVE_STAGED")) {
        int e = errno;
        if (!had_live) return say(err, elen, "Could not put the new title in place (%s).", strerror(e));
        if (rename(g_previous, g_live) == 0 && check_title_dir(g_live, NULL, 0, why, sizeof why) == 0)
            return say(err, elen, "Could not put the new title in place (%s). The previous version was restored.", strerror(e));
        plat_log("title update: RESTORE FAILED after a failed swap (%s), live=%d previous=%d", why, exists(g_live), exists(g_previous));
        return say(err, elen, "Could not put the new title in place (%s) and the previous version could not be restored. "
                              "It is in the folder " "." APP_TITLE_ID ".previous; use FTP to rename it back to " APP_TITLE_ID ".", strerror(e));
    }
    char found[64] = "";
    int bad = check_title_dir(g_live, found, sizeof found, why, sizeof why);
    if (!bad && test_hook("DEBRID_TEST_TITLE_FAIL_VERIFY")) bad = say(why, sizeof why, "forced by a test");
    if (!bad && strcmp(found, expected)) bad = say(why, sizeof why, "its version is %s, not %s", found, expected);
    if (!bad) return 0;
    // The new folder is not good: it goes back to the staged name, and the old one back to live.
    int moved_back = rename(g_live, g_staged) == 0;
    if (!had_live) {
        if (moved_back) return say(err, elen, "The new title did not pass its check (%s), so it was not installed.", why);
        return say(err, elen, "The new title did not pass its check (%s) and could not be taken out of the way.", why);
    }
    char again[200] = "";
    if (moved_back && rename(g_previous, g_live) == 0 && check_title_dir(g_live, NULL, 0, again, sizeof again) == 0)
        return say(err, elen, "The new title did not pass its check (%s). The previous version was restored.", why);
    plat_log("title update: RESTORE FAILED after a failed check (%s), live=%d previous=%d", again, exists(g_live), exists(g_previous));
    return say(err, elen, "The new title did not pass its check (%s) and the previous version could not be restored. "
                          "It is in the folder ." APP_TITLE_ID ".previous; use FTP to rename it back to " APP_TITLE_ID ".", why);
}

// After a crash during a swap: the live folder is missing and the previous one is a title, so rename it back. A crash
// can only leave live missing (staged -> live is one rename of a folder that was verified before). A live folder that
// is there is never moved or removed from here, even if it does not look like a title: it may be the user's own
// files (an FTP copy in progress). Called with the folders locked. Returns 1 when something was restored.
static int recover_previous(void) {
    char why[200];
    if (exists(g_live) || !exists(g_previous)) return 0;
    if (check_title_dir(g_previous, NULL, 0, why, sizeof why)) {
        plat_log("title update: no title in %s and the previous folder is not usable either (%s); left as it is", g_live, why);
        return 0;
    }
    if (rename(g_previous, g_live)) {
        plat_log("title update: could not put the previous title back: %s", strerror(errno));
        return 0;
    }
    plat_log("title update: the previous title was put back (an update was interrupted)");
    return 1;
}

void titleupdate_init(void) {
    paths();
    pthread_mutex_lock(&g_fs_lock);
    recover_previous();
    if (exists(g_live) && exists(g_previous)) {
        char why[200];
        if (check_title_dir(g_live, NULL, 0, why, sizeof why))
            plat_log("title update: %s does not look like a complete title (%s); it and %s are left as they are", g_live, why, g_previous);
    }
    if (exists(g_staged)) remove_tree(g_staged);
    if (exists(g_work)) remove_tree(g_work);
    pthread_mutex_unlock(&g_fs_lock);
}

// ---------- the job ----------

typedef struct {
    char zip_url[512], sha_url[512], sums_url[512], tag[64];
    long long size;
    int kraken;
    int launch; // start the title once it is installed: it was open when the update was asked for (and still is at the swap)
} job;

static int run_job(job *j, char *err, size_t elen) {
    char zip[700], part[720], want[65] = "", have[65], tagv[40], found[64] = "", why[200];
    snprintf(zip, sizeof zip, "%s/" TITLE_ZIP, g_work);
    snprintf(part, sizeof part, "%s.part", zip);

    // the checksum the package must have: the release's .sha256 asset, or its line in the release's SHA256SUMS
    set_phase("downloading", 0, j->size);
    if (!j->sha_url[0] && !j->sums_url[0]) return say(err, elen, "The release has no checksum for the title package, so it was not installed.");
    {
        sbuf b;
        sb_init(&b);
        char e2[200] = "";
        int rc = fetch(j->sha_url[0] ? j->sha_url : j->sums_url, NULL, &b, 8192, 0, e2, sizeof e2);
        if (rc) say(err, elen, "Could not get the title package's checksum (%s).", e2);
        else if (j->sha_url[0] && (!b.data || sha256_text(b.data, want))) rc = say(err, elen, "The title package's checksum file is not a SHA-256 checksum.");
        else if (!j->sha_url[0] && (!b.data || sha256_for(b.data, TITLE_ZIP, want)))
            rc = say(err, elen, "The release's SHA256SUMS has no SHA-256 checksum for the title package, so it was not installed.");
        sb_free(&b);
        if (rc) return -1;
    }

    if (j->size <= 0) j->size = remote_size(j->zip_url); // the release does not say: ask the server, for the space check
    set_phase("downloading", 0, j->size);
    long long need = j->size > 0 ? j->size : 0;
    long long free_bytes = plat_free_space(plat_app_dir());
    if (free_bytes >= 0 && need && free_bytes < need + (64ll << 20)) return say(err, elen, "There is not enough free space to download the title package.");
    if (mkdir_p(g_work)) return say(err, elen, "Could not make a folder for the download (%s).", strerror(errno));
    FILE *f = fopen(part, "wb");
    if (!f) return say(err, elen, "Could not write the download (%s).", strerror(errno));
    char e2[200] = "";
    int rc = fetch(j->zip_url, f, NULL, MAX_ZIP_BYTES, 1, e2, sizeof e2);
    if (!rc && (fflush(f) || fsync(fileno(f)))) snprintf(e2, sizeof e2, "%s", strerror(errno)), rc = -1;
    fclose(f);
    if (rc && strstr(e2, "larger")) return say(err, elen, "The title package is larger than the allowed 2 GiB.");
    if (rc) return say(err, elen, "Could not download the title package (%s).", e2);
    struct stat st;
    if (stat(part, &st) || (j->size > 0 && st.st_size != j->size))
        return say(err, elen, "The title package did not download completely.");
    if (rename(part, zip)) return say(err, elen, "Could not keep the download (%s).", strerror(errno));

    // checksum, then everything in the package, before anything is unpacked
    set_phase("verifying", 0, st.st_size);
    long long size = 0;
    if (sha256_file(zip, have, &size)) return say(err, elen, "Could not read the downloaded title package.");
    if (strcmp(have, want)) return say(err, elen, "The title package does not match its checksum, so it was not installed.");
    walk *w = calloc(1, sizeof *w);
    if (!w) return say(err, elen, "Out of memory.");
    int bad = walk_zip(zip, w, err, elen);
    if (!bad && !w->have_eboot) bad = say(err, elen, "The title package has no eboot.bin.");
    if (!bad && !w->have_param) bad = say(err, elen, "The title package has no sce_sys/param.json.");
    char id[64] = "", ver[64] = "";
    if (!bad) {
        json_string(json_find(w->param, "titleId"), id, sizeof id);
        json_string(json_find(w->param, "contentVersion"), ver, sizeof ver);
        if (strcmp(id, APP_TITLE_ID)) bad = say(err, elen, "The title package is for a different title (%s).", id[0] ? id : "none named");
    }
    if (!bad) {
        display_version(ver, tagv, sizeof tagv);
        if (!tagv[0] || update_version_cmp(tagv, j->tag) != 0)
            bad = say(err, elen, "The title package is version %s but the release is %s.", tagv[0] ? tagv : "unknown", j->tag);
    }
    long long declared = w->declared;
    free(w);
    if (bad) return -1;
    pthread_mutex_lock(&g_lock);
    snprintf(g_version, sizeof g_version, "%s", ver);
    pthread_mutex_unlock(&g_lock);

    // unpack next to the live folder
    set_phase("staging", 0, declared);
    free_bytes = plat_free_space(g_brew);
    if (free_bytes >= 0 && free_bytes < declared + (64ll << 20)) return say(err, elen, "There is not enough free space to unpack the title package.");
    if (exists(g_staged) && remove_tree(g_staged)) return say(err, elen, "Could not clear an older unpacked update.");
    if (mkdir_p(g_brew) || mkdir(g_staged, 0755)) return say(err, elen, "Could not make a folder for the new title (%s).", strerror(errno));
    w = calloc(1, sizeof *w);
    if (!w) return say(err, elen, "Out of memory.");
    w->extract = 1;
    w->dest = g_staged;
    w->total = declared;
    bad = walk_zip(zip, w, err, elen);
    free(w);
    if (bad) return -1;
    if (check_title_dir(g_staged, found, sizeof found, why, sizeof why)) return say(err, elen, "The unpacked title is not complete (%s).", why);
    if (strcmp(found, ver)) return say(err, elen, "The unpacked title is version %s, not %s.", found, ver);
    unlink(zip); // not needed any more: the space is for the swap

    // wait for the title to close
    set_phase("waiting_for_title_exit", 0, 0);
    int64_t t0 = plat_now_ms();
    while (title_running()) {
        if (httpd_stopped()) return say(err, elen, "The service is stopping.");
        if (plat_now_ms() - t0 >= wait_limit_ms()) {
            long long lim = wait_limit_ms();
            if (lim >= 60000) return say(err, elen, "The title was still open after %lld minutes, so the update was not installed. Close it and try again.", lim / 60000);
            return say(err, elen, "The title was still open after %lld seconds, so the update was not installed. Close it and try again.", lim / 1000);
        }
        plat_sleep_ms(500);
    }

    // A title that was closed long before the swap (the user went on to a game) is not started over what they are doing.
    int64_t seen = title_seen_ms_ago();
    if (j->launch && (seen < 0 || seen > relaunch_within_ms())) {
        j->launch = 0;
        plat_log("title update: the title has been closed for a while; it will not be started after the update");
    }
    set_phase("installing", 0, 0);
    pthread_mutex_lock(&g_fs_lock);
    if (!exists(g_live) && exists(g_previous)) recover_previous(); // a crash during an earlier swap, not yet seen
    int rc2 = swap_in(ver, err, elen);
    pthread_mutex_unlock(&g_fs_lock);
    if (rc2) return -1;
    plat_log("title update: version %s installed", found);
    return 0;
}

static void *job_main(void *arg) {
    job *j = arg;
    char err[400] = "";
    paths();
    int rc = run_job(j, err, sizeof err);
    int launch = j->launch, kraken = j->kraken;
    char expected[64];
    snprintf(expected, sizeof expected, "%s", j->tag);
    free(j);
    pthread_mutex_lock(&g_fs_lock);
    if (exists(g_staged)) remove_tree(g_staged);
    if (exists(g_work)) remove_tree(g_work);
    pthread_mutex_unlock(&g_fs_lock);
    if (rc) {
        plat_log("title update failed: %s", err);
        pthread_mutex_lock(&g_lock);
        snprintf(g_error, sizeof g_error, "%s", err);
        snprintf(g_phase, sizeof g_phase, "failed");
        g_running = 0;
        pthread_mutex_unlock(&g_lock);
        return NULL;
    }
    set_phase("rescanning", 0, 0);
    char warning[300] = "";
    int scanned = smp_scan();
    if (kraken || km_active()) {
        // Kraken may still be serving the old directory after the swap.
        // Never relaunch that mount, even if the scan request succeeded.
        int ready = 0;
        int64_t until = plat_now_ms() + 90000;
        while (!httpd_stopped() && plat_now_ms() < until) {
            char why[240];
            int result = km_registered(g_live, APP_TITLE_ID, expected, why, sizeof why);
            if (result == KM_READY) {
#ifdef __PROSPERO__
                struct stat live, mounted;
                ready = !stat(g_live, &live) && !stat("/system_ex/app/" APP_TITLE_ID, &mounted) &&
                        live.st_ino == mounted.st_ino;
#else
                ready = 1;
#endif
                if (ready) break;
            }
            if (result == KM_ERROR) break;
            plat_sleep_ms(2000);
        }
        if (!ready) {
            launch = 0;
            snprintf(warning, sizeof warning, "Update saved. Wait for Kraken Mount to register the new version before opening Debrid Manager.");
        }
    } else {
        if (!scanned) {
            plat_log("title update: ShadowMountPlus did not answer");
            snprintf(warning, sizeof warning, "ShadowMountPlus did not answer, so the new title may show up after its next scan.");
        }
        plat_sleep_ms(1500);
    }
    int launched = !launch;
    if (!launch && warning[0]) plat_log("title update: no automatic relaunch. %s", warning);
    else if (!launch) plat_log("title update: the title was not open when the update was asked for, so it is not started; the new version is installed");
    else launched = launch_title() == 0;
    for (int tries = 1; !launched && tries < 8 && !httpd_stopped(); tries++) {
        plat_sleep_ms(1500);
        launched = launch_title() == 0;
    }
    if (!launched) {
        plat_log("title update: the title could not be started");
        size_t n = strlen(warning);
        snprintf(warning + n, sizeof warning - n, "%sOpen Debrid Manager from the home screen.", n ? " " : "");
    }
    pthread_mutex_lock(&g_lock);
    snprintf(g_warning, sizeof g_warning, "%s", warning);
    snprintf(g_phase, sizeof g_phase, "done");
    g_running = 0;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

// ---------- the API ----------

// Are a and b the same folder, by name or by real path? A trailing slash does not matter.
static int same_place(const char *a, const char *b) {
    char x[1100], y[1100], rx[PATH_MAX], ry[PATH_MAX];
    snprintf(x, sizeof x, "%s", a);
    snprintf(y, sizeof y, "%s", b);
    for (size_t n = strlen(x); n > 1 && x[n - 1] == '/';) x[--n] = 0;
    for (size_t n = strlen(y); n > 1 && y[n - 1] == '/';) y[--n] = 0;
    if (!strcmp(x, y)) return 1;
    return realpath(x, rx) && realpath(y, ry) && !strcmp(rx, ry);
}

static void installed_version(char *out, size_t len, char *raw, size_t rawlen) { // "" when there is no title
    char why[100], content[64] = "";
    out[0] = 0;
    if (raw) raw[0] = 0;
    pthread_mutex_lock(&g_fs_lock);
    int ok = check_title_dir(g_live, content, sizeof content, why, sizeof why) == 0;
    pthread_mutex_unlock(&g_fs_lock);
    if (!ok) return;
    display_version(content, out, len);
    if (raw) snprintf(raw, rawlen, "%s", content);
}

void titleupdate_json(sbuf *out, int fresh) {
    paths();
    pthread_mutex_lock(&g_lock);
    int running = g_running;
    pthread_mutex_unlock(&g_lock);
    title_release rel;
    update_title_release(&rel, running ? -1 : fresh); // never asks GitLab in the middle of an update
    char inst[40], raw[64], latest[64];
    installed_version(inst, sizeof inst, raw, sizeof raw);
    display_version(rel.tag[0] == 'v' || rel.tag[0] == 'V' ? rel.tag + 1 : rel.tag, latest, sizeof latest);
    int newer = latest[0] && (!inst[0] || update_version_cmp(latest, inst) > 0);
    int checksum = rel.sha_url[0] || rel.sums_url[0];
    int available = rel.has_zip && newer;
    pthread_mutex_lock(&g_lock);
    sb_puts(out, "{\"ok\":true,\"title_id\":\"" APP_TITLE_ID "\",\"installed\":");
    sb_json_str(out, inst);
    sb_puts(out, ",\"installed_content_version\":");
    sb_json_str(out, raw);
    sb_puts(out, ",\"latest\":");
    sb_json_str(out, latest);
    sb_puts(out, ",\"tag\":");
    sb_json_str(out, rel.tag);
    sb_printf(out, ",\"newer\":%s,\"asset\":%s,\"checksum\":%s,\"available\":%s,\"size\":%lld,\"check_error\":", newer ? "true" : "false",
              rel.has_zip ? "true" : "false", checksum ? "true" : "false", available ? "true" : "false", rel.zip_size);
    sb_json_str(out, rel.error);
    sb_printf(out, ",\"running\":%s,\"phase\":\"%s\",\"done\":%lld,\"total\":%lld,\"error\":", g_running ? "true" : "false", g_phase, g_done, g_total);
    sb_json_str(out, g_error);
    sb_puts(out, ",\"warning\":");
    sb_json_str(out, g_warning);
    sb_puts(out, ",\"version\":");
    sb_json_str(out, g_version);
    sb_puts(out, "}");
    pthread_mutex_unlock(&g_lock);
}

int titleupdate_start(char *err, size_t elen) {
    paths();
    pthread_mutex_lock(&g_lock);
    int busy = g_running;
    pthread_mutex_unlock(&g_lock);
    if (busy) return say(err, elen, "A title update is already in progress.");
    title_release rel;
    update_title_release(&rel, 0);
    if (!rel.tag[0]) return say(err, elen, "%s", rel.error[0] ? rel.error : "No release information yet. Check for updates first.");
    if (!rel.has_zip) return say(err, elen, "This release has no title package.");
    if (!rel.sha_url[0] && !rel.sums_url[0]) return say(err, elen, "The release has no checksum for the title package, so it was not installed.");
    char inst[40], raw[64], latest[64];
    installed_version(inst, sizeof inst, raw, sizeof raw);
    display_version(rel.tag[0] == 'v' || rel.tag[0] == 'V' ? rel.tag + 1 : rel.tag, latest, sizeof latest);
    if (!latest[0]) return say(err, elen, "The release's version could not be read.");
    if (inst[0] && update_version_cmp(latest, inst) <= 0) return say(err, elen, "The title is already up to date.");
    // ShadowMountPlus lists the title from some other folder (a USB drive's homebrew folder): installing here would leave
    // two copies of one title. It is the user's to move.
    char where[1100] = "";
    if (smp_game_path(APP_TITLE_ID, where, sizeof where) == 1 && where[0] && !same_place(where, g_live))
        return say(err, elen, "Debrid Manager is installed in another folder (%s). Move it to %s, or remove that copy, and try again.", where, g_live);
    job *j = calloc(1, sizeof *j);
    if (!j) return say(err, elen, "Out of memory.");
    j->kraken = km_active();
    j->launch = title_running(); // the title is open now (the request that asked for this came from it, as a rule)
    snprintf(j->zip_url, sizeof j->zip_url, "%s", rel.zip_url);
    snprintf(j->sha_url, sizeof j->sha_url, "%s", rel.sha_url);
    snprintf(j->sums_url, sizeof j->sums_url, "%s", rel.sums_url);
    snprintf(j->tag, sizeof j->tag, "%s", latest);
    j->size = rel.zip_size;
    pthread_mutex_lock(&g_lock);
    if (g_running) { // another request got in
        pthread_mutex_unlock(&g_lock);
        free(j);
        return say(err, elen, "A title update is already in progress.");
    }
    g_running = 1;
    g_error[0] = g_warning[0] = g_version[0] = 0;
    g_done = g_total = 0;
    snprintf(g_phase, sizeof g_phase, "downloading");
    pthread_mutex_unlock(&g_lock);
    pthread_mutex_lock(&g_fs_lock);
    if (!exists(g_live) && exists(g_previous)) recover_previous();
    if (exists(g_staged)) remove_tree(g_staged);
    if (exists(g_work)) remove_tree(g_work);
    pthread_mutex_unlock(&g_fs_lock);
    if (plat_start_thread(job_main, j)) {
        free(j);
        pthread_mutex_lock(&g_lock);
        g_running = 0;
        snprintf(g_phase, sizeof g_phase, "idle");
        pthread_mutex_unlock(&g_lock);
        return say(err, elen, "Could not start the update.");
    }
    plat_log("title update: started (%s)", rel.tag);
    return 0;
}
