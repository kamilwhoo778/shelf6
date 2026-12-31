// Routes of the loopback JSON API the title calls (and the tests). The service has no page of its own.
#include "app.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/socket.h>


static void json_err(int fd, int status, const char *msg) {
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":false,\"error\":");
    sb_json_str(&b, msg);
    sb_puts(&b, "}");
    http_send_json(fd, status, &b);
    sb_free(&b);
}

static void json_ok(int fd) {
    sbuf b = {(char *)"{\"ok\":true}", 11, 0};
    http_send_json(fd, 200, &b);
}

// The provider a request names (?provider= or form field), -1 when none is given or it is unknown.
static int req_provider(http_req *r) {
    char id[32];
    if (!form_get(r->query, "provider", id, sizeof id) && !(r->body && form_get(r->body, "provider", id, sizeof id)))
        return -1;
    return prov_find(id);
}

static int64_t g_started_ms;

/* A new value at every start of the service: the title forgets what it knows about jobs when it changes (job numbers
   start again at 1 after a restart, so a number alone does not say which job it was). */
static char g_boot_id[40];

void api_init(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    g_started_ms = plat_now_ms();
    snprintf(g_boot_id, sizeof g_boot_id, "%llx-%lx-%x", (unsigned long long)ts.tv_sec, (unsigned long)ts.tv_nsec, (unsigned)getpid());
}

// Answers from memory only (no provider, no disk): the title polls this to find the service and to see its version.
static void route_health(http_req *r) {
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"app\":\"" APP_NAME "\",\"version\":\"%s\",\"protocol\":%d,\"pid\":%d,\"port\":%d,"
                  "\"mode\":\"%s\",\"uptime_s\":%lld,\"title_seen_ms_ago\":%lld,\"boot_id\":\"%s\"}",
              APP_VERSION, DM_PROTOCOL, (int)getpid(), httpd_port(), plat_mode(),
              (long long)((plat_now_ms() - g_started_ms) / 1000), (long long)title_seen_ms_ago(), g_boot_id);
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_status(http_req *r) {
    char ip[64];
    accounts_look(); // what is not known yet is asked for meanwhile: this answers at once
    plat_local_ip(ip, sizeof ip);
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"app\":\"" APP_NAME "\",\"version\":\"%s\",\"mode\":\"%s\",\"ip\":\"%s\",\"port\":%d,\"default_folder\":",
              APP_VERSION, plat_mode(), ip, httpd_port());
    char folder[1024];
    dl_default_folder(folder, sizeof folder);
    sb_json_str(&b, folder);
    sb_puts(&b, ",\"providers\":{");
    for (int p = 0; p < PROV_COUNT; p++) {
        sb_printf(&b, "%s\"%s\":{\"title\":\"%s\",\"sign_in_available\":%s,\"key_file\":", p ? "," : "", providers[p].id, providers[p].title,
                  signin_available(p) ? "true" : "false");
        sb_json_str(&b, cred_path(p));
        sb_puts(&b, ",");
        accounts_json(p, &b);
        sb_puts(&b, "}");
    }
    sb_puts(&b, "}}");
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

// Signing in with a device code: POST starts it (nothing happens when one runs already), GET tells how it goes.
// The reply is what the page shows: the code, where to enter it, and whether it waits or stopped.
static void route_signin(http_req *r, int start) {
    int p = req_provider(r);
    if (p < 0) {
        json_err(r->fd, 400, "unknown provider");
        return;
    }
    if (start && signin_start(p) == -2) {
        char msg[200];
        snprintf(msg, sizeof msg, "%s cannot be signed in to in this build", providers[p].title);
        json_err(r->fd, 400, msg);
        return;
    }
    sbuf b;
    sb_init(&b);
    signin_json(p, &b);
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_signin_cancel(http_req *r) {
    int p = req_provider(r);
    if (p < 0) {
        json_err(r->fd, 400, "unknown provider");
        return;
    }
    signin_cancel(p);
    json_ok(r->fd);
}

static void route_logout(http_req *r) {
    int p = req_provider(r);
    if (p < 0) {
        json_err(r->fd, 400, "unknown provider");
        return;
    }
    signin_cancel(p); // a sign-in that still waits must not store a key after this
    if (p == PROV_RD) rd_signout();
    cred_clear(p);
    accounts_forget(p);
    plat_log("logout: %s key removed", providers[p].title);
    json_ok(r->fd);
}

static void route_list(http_req *r) {
    char kind[16], fresh[8], key[256], err[300] = "", offset[24] = "", limit[24] = "";
    form_get(r->query, "kind", kind, sizeof kind);
    form_get(r->query, "fresh", fresh, sizeof fresh);
    form_get(r->query, "offset", offset, sizeof offset);
    form_get(r->query, "limit", limit, sizeof limit);
    if (strcmp(kind, "torrents") && strcmp(kind, "webdl") && strcmp(kind, "usenet")) {
        json_err(r->fd, 400, "kind must be torrents, webdl or usenet");
        return;
    }
    if (cred_get(PROV_TORBOX, key, sizeof key)) {
        json_err(r->fd, 401, "not logged in");
        return;
    }
    char path[128];
    int start = atoi(offset), count = atoi(limit);
    if (start < 0 || count < 0 || count > 1000) { json_err(r->fd, 400, "invalid list page"); return; }
    snprintf(path, sizeof path, "%s/mylist?limit=%d&offset=%d%s", kind, count ? count : 1000, start,
             fresh[0] == '1' ? "&bypass_cache=true" : "");
    sbuf b;
    sb_init(&b);
    int status = tb_get(path, key, &b, err, sizeof err);
    memset(key, 0, sizeof key);
    if (!status) json_err(r->fd, 502, err);
    else http_send(r->fd, status, "application/json; charset=utf-8", b.data ? b.data : "{}", b.data ? b.len : 2, NULL);
    sb_free(&b);
}

// Live search: GET /api/search?q=&platform=&provider=&fresh=
static void route_search(http_req *r) {
    char q[768] = "", platform[16] = "", provider[16] = "", fresh[8] = "";
    form_get(r->query, "q", q, sizeof q);
    form_get(r->query, "platform", platform, sizeof platform);
    form_get(r->query, "provider", provider, sizeof provider);
    form_get(r->query, "fresh", fresh, sizeof fresh);
    sbuf b;
    sb_init(&b);
    int status = search_json(q, platform, provider, fresh[0] == '1', &b);
    http_send(r->fd, status, "application/json; charset=utf-8", b.data ? b.data : "{}", b.data ? b.len : 2, NULL);
    sb_free(&b);
}

// POST /api/search/add: provider, hash, magnet, name, cached, action (add; open: also answers with the item; download; install)
static void route_search_add(http_req *r) {
    char provider[16] = "", hash[64] = "", name[512] = "", action[16] = "", cached[8] = "";
    char *magnet = malloc(8192);
    if (!magnet) return;
    const char *body = r->body ? r->body : "";
    form_get(body, "provider", provider, sizeof provider);
    form_get(body, "hash", hash, sizeof hash);
    form_get(body, "magnet", magnet, 8192);
    form_get(body, "name", name, sizeof name);
    form_get(body, "cached", cached, sizeof cached);
    form_get(body, "action", action, sizeof action);
    sbuf b;
    sb_init(&b);
    int status = search_add(provider, hash, magnet, name, !strcmp(cached, "true") || !strcmp(cached, "1"), action, &b);
    memset(magnet, 0, 8192);
    free(magnet);
    http_send(r->fd, status, "application/json; charset=utf-8", b.data ? b.data : "{}", b.data ? b.len : 2, NULL);
    sb_free(&b);
}

// Real-Debrid: /api/rd/torrents?page=&limit=, /api/rd/downloads?page=&limit=, /api/rd/info?id=
static void route_rd(http_req *r, const char *what) {
    char page[16], limit[16], id[64], err[300] = "", tok[256];
    int logged = cred_get(PROV_RD, tok, sizeof tok) == 0;
    memset(tok, 0, sizeof tok);
    if (!logged) {
        json_err(r->fd, 401, "not logged in");
        return;
    }
    sbuf b;
    sb_init(&b);
    int status;
    if (!strcmp(what, "info")) {
        form_get(r->query, "id", id, sizeof id);
        status = rd_info(id, &b, err, sizeof err);
    } else if (!strcmp(what, "torrents") || !strcmp(what, "downloads")) {
        form_get(r->query, "page", page, sizeof page);
        form_get(r->query, "limit", limit, sizeof limit);
        int lim = atoi(limit);
        status = rd_list(what, atoi(page), lim > 0 && lim <= 1000 ? lim : 100, &b, err, sizeof err);
    } else {
        sb_free(&b);
        json_err(r->fd, 404, "unknown API call");
        return;
    }
    if ((status == 200 || status == 204) && b.data) http_send_json(r->fd, 200, &b);
    else json_err(r->fd, status == 401 ? 401 : status >= 400 && status < 500 ? status : 502, err[0] ? err : "no answer");
    sb_free(&b);
}

// AllDebrid: /api/ad/magnets?page=&limit= (the torrents), /api/ad/links?page=&limit= (the saved links), /api/ad/files?id= (one torrent)
static void route_ad(http_req *r, const char *what) {
    char page[16], limit[16], id[64], err[300] = "", key[256];
    const int logged = cred_get(PROV_AD, key, sizeof key) == 0;
    memset(key, 0, sizeof key);
    if (!logged) {
        json_err(r->fd, 401, "not logged in");
        return;
    }
    sbuf b;
    sb_init(&b);
    int status;
    if (!strcmp(what, "files") || !strcmp(what, "info")) {
        form_get(r->query, "id", id, sizeof id);
        status = !strcmp(what, "info") ? ad_info(id, &b, err, sizeof err) : ad_files(id, &b, err, sizeof err);
    } else if (!strcmp(what, "magnets") || !strcmp(what, "links")) {
        form_get(r->query, "page", page, sizeof page);
        form_get(r->query, "limit", limit, sizeof limit);
        const int lim = atoi(limit);
        status = ad_list(what, atoi(page), lim > 0 && lim <= 1000 ? lim : 100, &b, err, sizeof err);
    } else {
        sb_free(&b);
        json_err(r->fd, 404, "unknown API call");
        return;
    }
    if (status == 200 && b.data) http_send_json(r->fd, 200, &b);
    else json_err(r->fd, status >= 400 && status < 500 ? status : 502, err[0] ? err : "no answer");
    sb_free(&b);
}

// Premiumize: /api/pm/folder?id= (the cloud's root without an id), /api/pm/transfers, /api/pm/unlock?url=
static void route_pm(http_req *r, const char *what) {
    char id[160], err[300] = "", key[256];
    int logged = cred_get(PROV_PM, key, sizeof key) == 0;
    memset(key, 0, sizeof key);
    if (!logged) {
        json_err(r->fd, 401, "not logged in");
        return;
    }
    sbuf b;
    sb_init(&b);
    int status;
    if (!strcmp(what, "folder")) {
        form_get(r->query, "id", id, sizeof id);
        status = pm_list("folder", id, &b, err, sizeof err);
    } else if (!strcmp(what, "transfers")) {
        status = pm_list("transfers", "", &b, err, sizeof err);
    } else if (!strcmp(what, "search")) {
        char query[768] = "";
        form_get(r->query, "q", query, sizeof query);
        if (!query[0]) { sb_free(&b); json_err(r->fd, 400, "enter a search query"); return; }
        status = pm_list("search", query, &b, err, sizeof err);
    } else if (!strcmp(what, "unlock")) { // what a hoster link would download: the page queues it file by file
        char *url = malloc(8192);
        if (!url) return;
        form_get(r->query, "url", url, 8192);
        int rc = pm_directdl(url, 0, &b, err, sizeof err);
        free(url);
        if (rc) json_err(r->fd, rc == 401 ? 401 : 502, err[0] ? err : "Premiumize gave no answer");
        else http_send_json(r->fd, 200, &b);
        sb_free(&b);
        return;
    } else {
        sb_free(&b);
        json_err(r->fd, 404, "unknown API call");
        return;
    }
    if (status == 200 && b.data) http_send_json(r->fd, 200, &b);
    else json_err(r->fd, status == 401 ? 401 : status >= 400 && status < 500 ? status : 502, err[0] ? err : "no answer");
    sb_free(&b);
}

// Is a newer release out? ?fresh=1 asks GitHub again instead of using the 6-hour cache.
static void route_update(http_req *r) {
    char fresh[8];
    form_get(r->query, "fresh", fresh, sizeof fresh);
    sbuf b;
    sb_init(&b);
    update_json(&b, fresh[0] == '1');
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

// The title's own update: GET shows the installed and latest versions and the running job, POST starts it.
static void route_title_update(http_req *r, int start) {
    char err[400] = "";
    sbuf b;
    sb_init(&b);
    if (start) {
        if (titleupdate_start(err, sizeof err)) {
            json_err(r->fd, 409, err);
            sb_free(&b);
            return;
        }
    }
    char fresh[8], cached[8];
    form_get(r->query, "fresh", fresh, sizeof fresh);
    form_get(r->query, "cached", cached, sizeof cached); // progress polls: never ask GitHub
    titleupdate_json(&b, start || cached[0] == '1' ? -1 : fresh[0] == '1');
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

// Streaming to the PS5's package installer: POST /api/stream (kind, url) -> {"url": local stream address, ...}.
static void route_stream_create(http_req *r) {
    char kind[16], err[300] = "";
    char *url = malloc(8192);
    if (!url) return;
    form_get(r->body, "kind", kind, sizeof kind);
    form_get(r->body, "url", url, 8192);
    sbuf b;
    sb_init(&b);
    if (stream_create(kind, url, NULL, &b, NULL, err, sizeof err)) json_err(r->fd, 400, err);
    else http_send_json(r->fd, 200, &b);
    memset(url, 0, 8192);
    free(url);
    sb_free(&b);
}

// What to install, from the form: kind rd/pm/pmfile/ad/url with url=, or a TorBox kind with id= and file_id=; name=. The link is
// allocated: free_source() wipes and frees it. -1 when there is no memory.
static int install_source(http_req *r, inst_source *s) {
    char id[32], file_id[32];
    memset(s, 0, sizeof *s);
    s->link = calloc(1, 8192);
    if (!s->link) return -1;
    form_get(r->body, "kind", s->kind, sizeof s->kind);
    form_get(r->body, "url", s->link, 8192);
    form_get(r->body, "id", id, sizeof id);
    form_get(r->body, "file_id", file_id, sizeof file_id);
    form_get(r->body, "name", s->name, sizeof s->name);
    if (!strcmp(s->kind, "torrents") || !strcmp(s->kind, "webdl") || !strcmp(s->kind, "usenet"))
        snprintf(s->link, 8192, "%lld:%lld", atoll(id), atoll(file_id));
    else if (!strcmp(s->kind, "pmgfs")) {
        size_t n = strlen(file_id), length = strlen(s->link);
        if (!n || n > 6 || strspn(file_id, "0123456789") != n || n + 1 + length >= 8192)
            s->link[0] = 0;
        else {
            memmove(s->link + n + 1, s->link, length + 1);
            memcpy(s->link, file_id, n);
            s->link[n] = ':';
        }
    }
    return 0;
}

static void free_source(inst_source *s) {
    if (s->link) memset(s->link, 0, 8192), free(s->link);
    s->link = NULL;
}

// What a package is and what an install of it would ask. Nothing is added or started.
static void route_install_check(http_req *r) {
    inst_source s;
    char err[300] = "";
    inst_check *c = calloc(1, sizeof *c);
    if (!c || install_source(r, &s)) {
        free(c);
        json_err(r->fd, 500, "Out of memory.");
        return;
    }
    if (instcheck_run(&s, iq_base_waiting, c, err, sizeof err)) json_err(r->fd, 400, err);
    else {
        sbuf b;
        sb_init(&b);
        sb_puts(&b, "{\"ok\":true,");
        instcheck_json(c, &b);
        sb_puts(&b, "}");
        http_send_json(r->fd, 200, &b);
        sb_free(&b);
    }
    free_source(&s);
    free(c);
}

// Install a .pkg from its link: adds it to the queue. accept= has the codes of the questions the player said yes to.
static void route_install(http_req *r) {
    inst_source s;
    char token[33], accept[128];
    if (install_source(r, &s)) {
        json_err(r->fd, 500, "Out of memory.");
        return;
    }
    form_get(r->body, "accept", accept, sizeof accept);
    sbuf b;
    sb_init(&b);
    int status = iq_add(&s, accept, token, &b);
    http_send_json(r->fd, status, &b);
    sb_free(&b);
    free_source(&s);
}

// The player's answer to an install that asks at its turn: id, go=1 (install it) or 0 (take it off the list).
static void route_install_answer(http_req *r) {
    char id[64], go[8];
    form_get(r->body, "id", id, sizeof id);
    form_get(r->body, "go", go, sizeof go);
    if (iq_answer(id, go[0] == '1')) json_err(r->fd, 409, "That install is not waiting for an answer.");
    else json_ok(r->fd);
}

static void route_stream_remove(http_req *r) {
    char id[64], force[8];
    form_get(r->body, "id", id, sizeof id);
    form_get(r->body, "force", force, sizeof force);
    if (iq_remove(id, force[0] == '1')) json_err(r->fd, 409, "it is still running: use Stop");
    else json_ok(r->fd);
}

static void route_streams(http_req *r) {
    sbuf b;
    sb_init(&b);
    iq_list_json(&b);
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static int cmp_str(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static void add_roots(sbuf *b) {
    char roots[66][300];
    int n = plat_roots(roots, 66);
    sb_puts(b, "\"roots\":[");
    for (int i = 0; i < n; i++) {
        if (i) sb_puts(b, ",");
        sb_json_str(b, roots[i]);
    }
    sb_puts(b, "]");
}

static void route_dirs(http_req *r) {
    char path[1024];
    form_get(r->query, "path", path, sizeof path);
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') path[--n] = 0;
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"ok\":true,");
    add_roots(&b);
    if (path[0]) {
        if (!plat_path_allowed(path)) {
            sb_free(&b);
            json_err(r->fd, 403, "this folder is outside /data and the USB drives");
            return;
        }
        DIR *d = opendir(path);
        if (!d) {
            char msg[1200];
            snprintf(msg, sizeof msg, "cannot open %s: %s", path, strerror(errno));
            sb_free(&b);
            json_err(r->fd, 404, msg);
            return;
        }
        char **names = NULL;
        int count = 0, cap = 0, nfiles = 0;
        sbuf files;
        sb_init(&files);
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char full[1300];
            snprintf(full, sizeof full, "%s/%s", path, e->d_name);
            int is_dir = e->d_type == DT_DIR;
            if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
                struct stat st;
                is_dir = !stat(full, &st) && S_ISDIR(st.st_mode);
            }
            if (!is_dir) {
                struct stat st;
                if (nfiles < 2000 && !stat(full, &st) && S_ISREG(st.st_mode)) {
                    sb_puts(&files, nfiles++ ? ",{\"name\":" : "{\"name\":");
                    sb_json_str(&files, e->d_name);
                    sb_printf(&files, ",\"size\":%lld}", (long long)st.st_size);
                }
                continue;
            }
            if (count == cap) {
                cap = cap ? cap * 2 : 64;
                char **nn = realloc(names, cap * sizeof *names);
                if (!nn) break;
                names = nn;
            }
            names[count++] = strdup(e->d_name);
            if (count >= 5000) break;
        }
        closedir(d);
        qsort(names, count, sizeof *names, cmp_str);
        sb_puts(&b, ",\"path\":");
        sb_json_str(&b, path);
        char parent[1024];
        snprintf(parent, sizeof parent, "%s", path);
        char *slash = strrchr(parent, '/');
        if (slash && slash != parent) *slash = 0;
        else snprintf(parent, sizeof parent, "/");
        sb_puts(&b, ",\"parent\":");
        if (plat_path_allowed(parent) && strcmp(parent, path)) sb_json_str(&b, parent);
        else sb_puts(&b, "null");
        struct statvfs vs;
        if (!statvfs(path, &vs)) sb_printf(&b, ",\"free\":%llu", (unsigned long long)vs.f_bavail * vs.f_frsize);
        sb_puts(&b, ",\"dirs\":[");
        for (int i = 0; i < count; i++) {
            if (i) sb_puts(&b, ",");
            sb_json_str(&b, names[i]);
            free(names[i]);
        }
        free(names);
        sb_printf(&b, "],\"files\":[%s]", files.data ? files.data : "");
        sb_free(&files);
    }
    sb_puts(&b, "}");
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_mkdir(http_req *r) {
    char path[1024];
    form_get(r->body, "path", path, sizeof path);
    if (!plat_path_allowed(path)) {
        json_err(r->fd, 403, "folders can be made under /data or a USB drive only");
        return;
    }
    if (mkdir_p(path)) {
        char msg[1200];
        snprintf(msg, sizeof msg, "cannot create %s: %s", path, strerror(errno));
        json_err(r->fd, 500, msg);
        return;
    }
    json_ok(r->fd);
}

static void route_download(http_req *r, int image) {
    char kind[16], id[32], file_id[32], folder[1024], subdir[512], name[768], err[300] = "";
    char *url = malloc(8192);
    if (!url) return;
    form_get(r->body, "kind", kind, sizeof kind);
    form_get(r->body, "id", id, sizeof id);
    form_get(r->body, "file_id", file_id, sizeof file_id);
    form_get(r->body, "folder", folder, sizeof folder);
    form_get(r->body, "subdir", subdir, sizeof subdir);
    form_get(r->body, "name", name, image ? sizeof name : 256);
    form_get(r->body, "url", url, 8192);
    size_t n = strlen(folder);
    while (n > 1 && folder[n - 1] == '/') folder[--n] = 0;
    long long fid = file_id[0] ? atoll(file_id) : -1;
    char size[32] = "";
    form_get(r->body, "size", size, sizeof size);
    long long need = 0, left = 0;
    int jid = image ? dl_add_image(kind, atoll(id), fid, url, folder, name, atoll(size), &need, &left, err, sizeof err)
                    : dl_add(kind, atoll(id), fid, url, folder, subdir, name, atoll(size), &need, &left, err, sizeof err);
    free(url);
    if (jid == -2) {
        sbuf b;
        sb_init(&b);
        sb_puts(&b, "{\"ok\":false,\"nospace\":true,\"error\":");
        sb_json_str(&b, err);
        sb_printf(&b, ",\"need\":%lld,\"free\":%lld}", need, left);
        http_send_json(r->fd, 507, &b);
        sb_free(&b);
        return;
    }
    if (jid < 0) {
        json_err(r->fd, 400, err);
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"id\":%d}", jid);
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_jobs(http_req *r) {
    sbuf b;
    sb_init(&b);
    dl_jobs_json(&b);
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_job_action(http_req *r, const char *action) {
    char id[32];
    form_get(r->body, "id", id, sizeof id);
    int jid = atoi(id), rc = 0;
    if ((!strcmp(action, "resume") || !strcmp(action, "move") || !strcmp(action, "password")) && smp_job_deleting(jid)) {
        json_err(r->fd, 409, "The downloaded files are being deleted.");
        return;
    }
    if (!strcmp(action, "cancel")) rc = dl_cancel(jid);
    else if (!strcmp(action, "pause")) rc = dl_pause(jid);
    else if (!strcmp(action, "resume")) rc = dl_retry(jid);
    else if (!strcmp(action, "remove")) rc = dl_remove(jid);
    else if (!strcmp(action, "order")) { // to=up|down|top: a queued job's turn
        char to[8] = "";
        form_get(r->body, "to", to, sizeof to);
        rc = dl_order(jid, to);
    }
    else if (!strcmp(action, "clear")) dl_clear_finished(), iq_clear_installed(1);
    else if (!strcmp(action, "password")) {
        char password[256] = "";
        form_get(r->body, "password", password, sizeof password);
        rc = password[0] ? dl_password(jid, password) : -1;
        memset(password, 0, sizeof password);
    } else if (!strcmp(action, "move")) {
        char folder[1024] = "", err[300] = "";
        form_get(r->body, "folder", folder, sizeof folder);
        rc = dl_move(jid, folder, err, sizeof err);
        if (rc) json_err(r->fd, rc == -2 ? 507 : 409, err);
        else json_ok(r->fd);
        return;
    } else {
        json_err(r->fd, 404, "unknown action");
        return;
    }
    if (rc == -2) json_err(r->fd, 409, "The downloaded files are being deleted.");
    else if (rc) json_err(r->fd, 409, "not possible in the job's current state");
    else json_ok(r->fd);
}

// Installing what finished downloads hold, through ShadowMountPlus (smp.c).
static void route_installs_add(http_req *r) {
    char *path = malloc(1100), dest[1024] = "", confirm[8] = "", base[8] = "";
    if (!path) {
        json_err(r->fd, 500, "Out of memory.");
        return;
    }
    form_get(r->body, "path", path, 1100);
    form_get(r->body, "destination", dest, sizeof dest);
    form_get(r->body, "confirm", confirm, sizeof confirm);
    form_get(r->body, "base_first", base, sizeof base);
    sbuf b;
    sb_init(&b);
    int status = path[0] ? smp_add(path, dest, confirm[0] == '1', base[0] == '1', &b) : 400;
    if (!path[0]) sb_puts(&b, "{\"ok\":false,\"error\":\"Choose what to install.\",\"code\":\"no_path\"}");
    http_send_json(r->fd, status, &b);
    sb_free(&b);
    free(path);
}

static void route_installs_dismiss(http_req *r) {
    char path[1100] = "";
    form_get(r->body, "path", path, sizeof path);
    sbuf b;
    sb_init(&b);
    int status = path[0] ? smp_dismiss(path, &b) : 400;
    if (!path[0]) sb_puts(&b, "{\"ok\":false,\"error\":\"Choose what to take off the list.\"}");
    http_send_json(r->fd, status, &b);
    sb_free(&b);
}

// POST installs/delete: path = an Install item, or job = a finished download. preview=1 answers what deleting its downloaded
// files would take, with a token; token= (from that answer) asks for the deletion, which runs in the background (smp.c).
static void route_installs_delete(http_req *r) {
    char *path = malloc(1100), job[16] = "", preview[8] = "", token[40] = "";
    if (!path) {
        json_err(r->fd, 500, "Out of memory.");
        return;
    }
    form_get(r->body, "path", path, 1100);
    form_get(r->body, "job", job, sizeof job);
    form_get(r->body, "preview", preview, sizeof preview);
    form_get(r->body, "token", token, sizeof token);
    int job_id = 0, digits = job[0] != 0;
    for (const char *c = job; *c; c++) digits &= *c >= '0' && *c <= '9';
    if (digits) job_id = atoi(job);
    sbuf b;
    sb_init(&b);
    int status = 400;
    if (path[0] && job[0]) sb_puts(&b, "{\"ok\":false,\"error\":\"Choose one thing to delete.\",\"code\":\"bad_request\"}");
    else if (job[0] && job_id <= 0) sb_puts(&b, "{\"ok\":false,\"error\":\"That is not a download.\",\"code\":\"bad_request\"}");
    else if (path[0] || job_id > 0) status = smp_delete_files(path, job_id, !strcmp(preview, "1"), token, &b);
    else sb_puts(&b, "{\"ok\":false,\"error\":\"Choose what to delete.\",\"code\":\"no_path\"}");
    http_send_json(r->fd, status, &b);
    sb_free(&b);
    free(path);
}

static void route_installs_cancel(http_req *r) {
    char path[1100] = "";
    form_get(r->body, "path", path, sizeof path);
    sbuf b;
    sb_init(&b);
    int status = smp_cancel(path, &b);
    http_send_json(r->fd, status, &b);
    sb_free(&b);
}

#ifndef __PROSPERO__
// Host tests only: whether the ShadowMountPlus allow-list lets an endpoint through, what the remover refuses, what
// making a game folder runnable does, and what the package reader makes of a file.
// Host tests only: starts the installer helper the way an install does.
static void route_install_selftest(http_req *r) {
    char why[200] = "";
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ready\":%d,\"why\":", inst_ready(why, sizeof why));
    sb_json_str(&b, why);
    sb_puts(&b, "}");
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_installs_selftest(http_req *r) {
    char what[16], endpoint[100], folder[1024], root[1024], path[1024], why[300] = "";
    form_get(r->query, "what", what, sizeof what);
    form_get(r->query, "endpoint", endpoint, sizeof endpoint);
    form_get(r->query, "folder", folder, sizeof folder);
    form_get(r->query, "root", root, sizeof root);
    form_get(r->query, "path", path, sizeof path);
    sbuf b;
    sb_init(&b);
    if (!strcmp(what, "call")) sb_printf(&b, "{\"http\":%d}", smp_selftest_call(endpoint, 0));
    else if (!strcmp(what, "state")) { // what the console's own records say (installed.c); db= points at another app.db
        char title[16], kind[8], cid[64], db[1024], ver[40], src[160];
        form_get(r->query, "title", title, sizeof title);
        form_get(r->query, "kind", kind, sizeof kind);
        form_get(r->query, "content_id", cid, sizeof cid);
        static char orig_db[1024] = "-";
        if (!strcmp(orig_db, "-")) snprintf(orig_db, sizeof orig_db, "%s", getenv("DEBRID_TEST_APP_DB") ? getenv("DEBRID_TEST_APP_DB") : "");
        int other_db = form_get(r->query, "db", db, sizeof db) != NULL;
        if (other_db) setenv("DEBRID_TEST_APP_DB", db, 1); // only for this question
        int st = installed_state(title, kind, cid, ver, sizeof ver, src, sizeof src);
        if (other_db) setenv("DEBRID_TEST_APP_DB", orig_db, 1);
        sb_printf(&b, "{\"state\":\"%s\",\"version\":", st == INST_YES ? "installed" : st == INST_NO ? "not_installed" : "unknown");
        sb_json_str(&b, ver);
        sb_puts(&b, ",\"source\":");
        sb_json_str(&b, src);
        sb_puts(&b, "}");
    } else if (!strcmp(what, "pkg")) { // what installed.c reads from a package file
        pkg_meta m;
        int rc = pkg_read_meta(path, &m);
        sb_printf(&b, "{\"rc\":%d,\"kind\":%d,\"title_id\":", rc, m.kind);
        sb_json_str(&b, m.title_id);
        sb_puts(&b, ",\"content_id\":");
        sb_json_str(&b, m.content_id);
        sb_puts(&b, ",\"title_name\":");
        sb_json_str(&b, m.title_name);
        sb_puts(&b, ",\"category\":");
        sb_json_str(&b, m.category);
        sb_puts(&b, ",\"app_ver\":");
        sb_json_str(&b, m.app_ver);
        sb_puts(&b, "}");
    } else if (!strcmp(what, "copy")) { // the copy ShadowMountPlus made (folder= the drive's homebrew folder, path= its name)
        int rc = smp_selftest_copy_runnable(folder, path, why, sizeof why);
        sb_printf(&b, "{\"rc\":%d,\"why\":", rc);
        sb_json_str(&b, why);
        sb_puts(&b, "}");
    } else if (!strcmp(what, "runnable")) { // a game folder made 0777 before it is installed
        int rc = smp_selftest_runnable(folder, root, path, why, sizeof why);
        sb_printf(&b, "{\"ok\":%s,\"why\":", rc == 0 ? "true" : "false");
        sb_json_str(&b, why);
        sb_puts(&b, "}");
    } else {
        int rc = smp_selftest_remove(folder, root, path, why, sizeof why);
        sb_printf(&b, "{\"removed\":%s,\"why\":", rc == 0 ? "true" : "false");
        sb_json_str(&b, why);
        sb_puts(&b, "}");
    }
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}
#endif

static void send_settings(int fd) {
    sbuf b;
    sb_init(&b);
    dl_settings_json(&b);
    http_send_json(fd, 200, &b);
    sb_free(&b);
}

// A form field as a number; -1 when it is not there.
static int form_int(const char *body, const char *name) {
    char v[16] = "";
    return form_get(body, name, v, sizeof v) && v[0] ? atoi(v) : -1;
}

static void route_settings(http_req *r) {
    char folder[1024] = "", dest[1024] = "";
    if (form_get(r->body, "folder", folder, sizeof folder) && !plat_path_allowed(folder)) {
        json_err(r->fd, 403, "folder not allowed (use /data/... or a USB drive /mnt/usbN/...)");
        return;
    }
    if (form_get(r->body, "install_destination", dest, sizeof dest) && !plat_path_allowed(dest)) {
        json_err(r->fd, 403, "install destination not allowed (use /data/homebrew or a USB drive's homebrew folder)");
        return;
    }
    dl_install_settings(form_int(r->body, "auto_install"), form_int(r->body, "delete_after_install"), dest);
    dl_settings(folder, form_int(r->body, "unpack"), form_int(r->body, "delete"), form_int(r->body, "parallel"),
                form_int(r->body, "connections"), form_int(r->body, "auto_remove_completed"), form_int(r->body, "date_order"));
    send_settings(r->fd);
}

static void route_space(http_req *r) {
    char folder[1024] = "", need[32] = "", archive[32] = "", files[32] = "", largest[32] = "", drives[8] = "";
    form_get(r->query, "folder", folder, sizeof folder);
    form_get(r->query, "need", need, sizeof need);
    form_get(r->query, "archive", archive, sizeof archive);
    form_get(r->query, "files", files, sizeof files);
    form_get(r->query, "largest", largest, sizeof largest);
    form_get(r->query, "drives", drives, sizeof drives);
    if (!plat_path_allowed(folder)) {
        json_err(r->fd, 403, "this folder is outside /data and the USB drives");
        return;
    }
    sbuf b;
    sb_init(&b);
    dl_space_json(&b, folder, atoll(need), atoll(archive), atoll(files), atoll(largest), drives[0] == '1');
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

static void route_log(http_req *r) {
    char path[600];
    snprintf(path, sizeof path, "%s/log.txt", plat_app_dir());
    FILE *f = fopen(path, "rb");
    if (!f) {
        http_send(r->fd, 200, "text/plain; charset=utf-8", "no log yet\n", 11, NULL);
        return;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        http_send(r->fd, 200, "text/plain; charset=utf-8", "no log yet\n", 11, NULL);
        return;
    }
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    long start = sz > 32768 ? sz - 32768 : 0;
    size_t want = (size_t)(sz - start);
    char *buf = malloc(want + 1);
    if (!buf) {
        fclose(f);
        http_send(r->fd, 500, "text/plain", "out of memory", 13, NULL);
        return;
    }
    fseek(f, start, SEEK_SET);
    size_t got = fread(buf, 1, want, f);
    fclose(f);
    buf[got] = 0;
    const char *out = buf;
    if (start > 0) {
        const char *nl = strchr(buf, '\n');
        if (nl && (size_t)(nl + 1 - buf) < got) {
            out = nl + 1;
            got -= (size_t)(out - buf);
        }
    }
    http_send(r->fd, 200, "text/plain; charset=utf-8", out, got, NULL);
    free(buf);
}

// SHA-256 of a downloaded file, to check it against a known checksum.
static void route_sha256(http_req *r) {
    char path[1024], hex[65];
    form_get(r->query, "path", path, sizeof path);
    if (!plat_path_allowed(path)) {
        json_err(r->fd, 403, "this file is outside /data and the USB drives");
        return;
    }
    long long size = 0;
    if (sha256_file(path, hex, &size)) {
        json_err(r->fd, 404, strerror(errno));
        return;
    }
    sbuf b;
    sb_init(&b);
    sb_printf(&b, "{\"ok\":true,\"size\":%lld,\"sha256\":\"%s\"}", size, hex);
    http_send_json(r->fd, 200, &b);
    sb_free(&b);
}

enum browse_resource { IGDB_EXPORT, GFS_EXPORT, IGDB_COVER, GFS_COVER };
#define COVER_MAX (4u << 20)
#define CATALOG_MAX (32u << 20) // the title takes as much: kMaxCatalogBytes in title/examples/debridmanager/core/browse.hpp

// No arbitrary fetches. The two exports and IGDB cover URL are built here.
// GFS uses HTTPS image origins only, with no redirects or account headers.
static int browse_origin(const char *url, const char *const *hosts, size_t count) {
    if (strncmp(url, "https://", 8)) return 0;
    for (const unsigned char *p = (const unsigned char *)url; *p; ++p)
        if (*p <= 32 || *p == 127 || *p == '\\') return 0;
    const char *host = url + 8;
    size_t n = strcspn(host, "/?#");
    if (host[n] != '/' || !host[n + 1]) return 0;
    for (size_t i = 0; i < count; ++i)
        if (n == strlen(hosts[i]) && !strncmp(host, hosts[i], n)) return 1;
    return 0;
}

static void route_browse(http_req *r, enum browse_resource resource) {
    char url[1024];
    int cover = resource == IGDB_COVER || resource == GFS_COVER;
    if (resource == IGDB_COVER) {
        const char *id = r->query;
        if ((strncmp(id, "co", 2) && strlen(id) != 20) || strlen(id) < 3 || strlen(id) > 32 ||
            strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != strlen(id)) {
            json_err(r->fd, 400, "Invalid cover");
            return;
        }
        snprintf(url, sizeof url, "https://images.igdb.com/igdb/image/upload/t_cover_big_2x/%.32s.jpg", id);
    } else if (resource == GFS_COVER) {
        static const char *const hosts[] = {"image.api.playstation.com", "i128.fastpic.org", "i129.fastpic.org",
                                             "m.media-amazon.com", "upload.wikimedia.org"};
        if (!r->body || r->body_len > 512 || strlen(r->body) != r->body_len ||
            !browse_origin(r->body, hosts, sizeof hosts / sizeof *hosts)) {
            json_err(r->fd, 400, "Invalid poster source");
            return;
        }
        snprintf(url, sizeof url, "%s", r->body);
    } else {
        const char *base = getenv("BROWSE_API_BASE"); // host tests point this at tests/mock_torbox.py
        snprintf(url, sizeof url, "%s/%s/export.csv", base && *base ? base : "https://rutracker.johninnl.dev/api",
                 resource == GFS_EXPORT ? "gfs" : "igdb");
    }
    sbuf b;
    sb_init(&b);
    int status = net_get_within(url, cover ? 10000 : 45000, &b);
    if (status == 200 && b.len && b.len <= (cover ? COVER_MAX : CATALOG_MAX))
        http_send(r->fd, 200, cover ? (b.data[0] == (char)0x89 ? "image/png" : "image/jpeg") : "text/csv", b.data, b.len, NULL);
    else if (status == 200 && b.len && !cover)
        json_err(r->fd, 413, "Catalog too large");
    else
        json_err(r->fd, 502, cover ? "Cover unavailable" : "Catalog unavailable");
    sb_free(&b);
}

// Cache checks are read-only. Adding a Web Download or resolving a link
// requires a separate request from the selected release and service.
static void route_browse_hoster(http_req *r) {
    char url[6200], err[300] = "", id[160], key[256];
    const int provider = req_provider(r);
    form_get(r->body, "url", url, sizeof url);
    static const char *const supported[] = {"1fichier.com", "mediafire.com", "www.mediafire.com", "mega.nz", "gofile.io",
        "akirabox.com", "akirabox.to", "archive.org", "buzzheavier.com", "datanodes.to", "datavaults.co",
        "vik1ngfile.site", "vikingfile.com"};
    // Direct hosts first, then GoFile (Premiumize queue) and TorBox-only hosts.
    const size_t allowed = provider == PROV_TORBOX ? sizeof supported / sizeof *supported : provider == PROV_PM ? 5 : 4;
    if (provider < 0 || strlen(url) > 2048 || !browse_origin(url, supported, allowed)) {
        json_err(r->fd, 400, "Unsupported service or host link");
        return;
    }
    if (!strncmp(url, "https://mega.nz/", 16) && (!strchr(url, '#') || !strchr(url, '#')[1])) {
        json_err(r->fd, 400, "The Mega link is missing its key. Choose another link.");
        return;
    }
    if (cred_get(provider, key, sizeof key)) {
        json_err(r->fd, 401, "Sign in to this service first.");
        return;
    }
    memset(key, 0, sizeof key);
    if (!strcmp(r->path, "/api/browse/web-cache")) {
        if (provider != PROV_TORBOX) {
            json_err(r->fd, 400, "Only TorBox checks Web Downloads.");
            return;
        }
        int cached = tb_web_cached(url);
        sbuf reply;
        sb_init(&reply);
        sb_printf(&reply, "{\"ok\":true,\"cached\":%s}", cached < 0 ? "null" : cached ? "true" : "false");
        http_send_json(r->fd, 200, &reply);
        sb_free(&reply);
        return;
    }
    int status;
    if (provider == PROV_RD || provider == PROV_AD) {
        char direct[8192] = "", name[1024] = "";
        long long size = -1;
        int chunks, permanent;
        int rc = provider == PROV_RD ?
            rd_unrestrict(url, direct, sizeof direct, name, sizeof name, &chunks, &size, &permanent, err, sizeof err) :
            ad_unlock(url, 55, NULL, NULL, direct, sizeof direct, name, sizeof name, &size, &permanent, err, sizeof err);
        int resolved = !rc && name[0] && direct[0] && strcmp(direct, url);
        memset(direct, 0, sizeof direct);
        if (!resolved) {
            json_err(r->fd, 502, err[0] ? err : "No file was returned. Try another service or link.");
            return;
        }
        sbuf files;
        sb_init(&files);
        sb_puts(&files, "{\"ok\":true,\"content\":[{\"path\":");
        sb_json_str(&files, name);
        sb_printf(&files, ",\"size\":%lld}]}", size);
        http_send_json(r->fd, 200, &files);
        sb_free(&files);
        return;
    }
    if (provider == PROV_TORBOX) {
        sbuf result;
        sb_init(&result);
        status = tb_web_add(url, &result, err, sizeof err);
        if (status == 200) http_send_json(r->fd, 200, &result);
        else json_err(r->fd, status, err[0] ? err : "Could not add this Web Download.");
        sb_free(&result);
        return;
    } else if (!strncmp(url, "https://gofile.io/", sizeof "https://gofile.io/" - 1)) {
        status = pm_search_add(url, id, sizeof id, err, sizeof err) ? 502 : 200;
    } else {
        sbuf files;
        sb_init(&files);
        int rc = pm_directdl(url, 1, &files, err, sizeof err);
        if (!rc) http_send_json(r->fd, 200, &files);
        else json_err(r->fd, rc, err[0] ? err : "Premiumize could not open this link.");
        sb_free(&files);
        return;
    }
    if (status == 200) json_ok(r->fd);
    else json_err(r->fd, status, err[0] ? err : "Could not start the transfer.");
}

void api_handle(http_req *r) {
    int get = !strcmp(r->method, "GET"), post = !strcmp(r->method, "POST");
    if (!strncmp(r->path, "/stream/", 8)) {
        if (get || !strcmp(r->method, "HEAD")) stream_handle(r);
        else http_send(r->fd, 405, "text/plain", "method not allowed", 18, NULL);
        return;
    }
    if (strncmp(r->path, "/api/", 5)) { // no page, no files: only the API and the install streams are served
        http_send(r->fd, 404, "text/plain", "not found", 9, NULL);
        return;
    }
    const char *p = r->path + 5;
    if (post && !r->has_app_header) { // a page on another site cannot send this header without CORS
        json_err(r->fd, 403, "missing X-Debrid-Manager header");
        return;
    }
    if (get && !strcmp(p, "health")) route_health(r);
    else if (get && !strcmp(p, "status")) route_status(r);
    else if (get && !strcmp(p, "list")) route_list(r);
    else if (post && !strcmp(p, "browse/check")) {
        sbuf result;
        sb_init(&result);
        int status = browse_check(prov_find(r->query), r->body, r->body_len, &result);
        if (status == 200) http_send_json(r->fd, 200, &result);
        else json_err(r->fd, status, "Cache check failed");
        sb_free(&result);
    }
    else if (post && !strcmp(p, "browse/catalog")) route_browse(r, IGDB_EXPORT);
    else if (post && !strcmp(p, "browse/web-status")) {
        char id[32];
        form_get(r->body, "id", id, sizeof id);
        if (!id[0] || strspn(id, "0123456789") != strlen(id) || atoll(id) <= 0) {
            json_err(r->fd, 400, "Invalid Web Download ID");
            return;
        }
        sbuf result;
        sb_init(&result);
        tb_web_status(atoll(id), &result);
        http_send_json(r->fd, 200, &result);
        sb_free(&result);
    }
    else if (post && !strcmp(p, "browse/gfs")) route_browse(r, GFS_EXPORT);
    else if (post && !strcmp(p, "browse/poster")) route_browse(r, GFS_COVER);
    else if (post && (!strcmp(p, "browse/hoster") || !strcmp(p, "browse/web-cache"))) route_browse_hoster(r);
    else if (get && r->has_app_header && !strcmp(p, "browse/cover")) route_browse(r, IGDB_COVER);
    else if (get && !strcmp(p, "search")) route_search(r);
    else if (post && !strcmp(p, "search/add")) route_search_add(r);
    else if (get && !strncmp(p, "rd/", 3)) route_rd(r, p + 3);
    else if (get && !strncmp(p, "ad/", 3)) route_ad(r, p + 3);
    else if (get && !strncmp(p, "pm/", 3)) route_pm(r, p + 3);
    else if (get && !strcmp(p, "signin")) route_signin(r, 0);
    else if (get && !strcmp(p, "update")) route_update(r);
    else if (get && !strcmp(p, "title/update")) route_title_update(r, 0);
    else if (post && !strcmp(p, "title/update")) route_title_update(r, 1);
    else if (get && !strcmp(p, "dirs")) route_dirs(r);
    else if (get && !strcmp(p, "jobs")) route_jobs(r);
    else if (get && !strcmp(p, "settings")) send_settings(r->fd);
    else if (get && !strcmp(p, "space")) route_space(r);
    else if (get && !strcmp(p, "log")) route_log(r);
    else if (get && !strcmp(p, "sha256")) route_sha256(r);
    else if (post && !strcmp(p, "signin")) route_signin(r, 1);
    else if (post && !strcmp(p, "signin/cancel")) route_signin_cancel(r);
    else if (post && !strcmp(p, "logout")) route_logout(r);
    else if (post && !strcmp(p, "mkdir")) route_mkdir(r);
    else if (post && !strcmp(p, "download")) route_download(r, 0);
    else if (post && !strcmp(p, "installs/image")) route_download(r, 1);
    else if (post && !strcmp(p, "settings")) route_settings(r);
    else if (post && !strcmp(p, "stream")) route_stream_create(r);
    else if (post && !strcmp(p, "install")) route_install(r);
    else if (post && !strcmp(p, "install/check")) route_install_check(r);
    else if (post && !strcmp(p, "install/answer")) route_install_answer(r);
    else if (post && !strcmp(p, "installer/attach")) inst_attach(r);
    else if (post && !strcmp(p, "stream/remove")) route_stream_remove(r);
    else if (post && !strcmp(p, "stream/clear")) iq_clear_installed(0), json_ok(r->fd);
    else if (get && !strcmp(p, "streams")) route_streams(r);
    else if (post && !strncmp(p, "jobs/", 5)) route_job_action(r, p + 5);
    else if (get && !strcmp(p, "installs")) {
        sbuf b;
        sb_init(&b);
        smp_installs_json(&b);
        http_send_json(r->fd, 200, &b);
        sb_free(&b);
    } else if (get && !strcmp(p, "installs/destinations")) {
        sbuf b;
        sb_init(&b);
        smp_destinations_json(&b, !strcmp(r->query, "images=1"));
        http_send_json(r->fd, 200, &b);
        sb_free(&b);
    } else if (get && !strcmp(p, "installs/icon")) smp_icon(r);
    else if (get && !strcmp(p, "installs/art")) smp_art(r);
    else if (post && !strcmp(p, "installs/add")) route_installs_add(r);
    else if (post && !strcmp(p, "installs/cancel")) route_installs_cancel(r);
    else if (post && !strcmp(p, "installs/dismiss")) route_installs_dismiss(r);
    else if (post && !strcmp(p, "installs/delete")) route_installs_delete(r);
    else if (post && !strcmp(p, "installs/rescan")) {
        smp_rescan();
        json_ok(r->fd);
    }
#ifndef __PROSPERO__
    else if (get && !strcmp(p, "installs/selftest")) route_installs_selftest(r);
    else if (get && !strcmp(p, "install/selftest")) route_install_selftest(r);
#endif
    else if (post && !strcmp(p, "quit")) {
        json_ok(r->fd);
        plat_log("quit requested");
        httpd_stop();
    } else json_err(r->fd, 404, "unknown API call");
}
