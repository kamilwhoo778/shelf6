// Kraken Mount's native API. Only the copy operation is used, never replace,
// move, remove, or cancel (the cancel endpoint acts on any user's current job).
#include "kraken.h"

#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum route { STATE, SETTINGS, INSTALL, JOB, MKDIR, COPY, SCANPATH };

static int request(enum route route, const char *body, sbuf *out) {
    static const char *const paths[] = {"state", "settings", "install", "files/job", "files/mkdir", "files/job", "scanpath"};
    int port = 8097;
#ifndef __PROSPERO__
    const char *override = getenv("DEBRID_KRAKEN_PORT");
    if (override && atoi(override) > 0 && atoi(override) < 65536) port = atoi(override);
#endif
    sb_init(out);
    if ((route >= MKDIR) != (body != NULL)) return 0;
    char url[128];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/api/%s", port, paths[route]);
    int code = mount_http(url, body, 16u << 20, out, NULL);
    if (body) return code == 204;
    if (code != 200 || !out->data) return 0;
    const char *end = json_end(out->data);
    return end && !end[strspn(end, " \t\r\n")];
}

static int flag(const char *entry, const char *key) {
    return json_bool(json_find(entry, key)) == 1;
}

static int matches(const char *entry, const char *key, const char *want) {
    char value[2048];
    return !json_string(json_find(entry, key), value, sizeof value) && !strcmp(want, value);
}

static int array(const char *obj, const char *key) {
    const char *v = json_find(obj, key);
    return v && *v == '[';
}

int km_state(sbuf *out) {
    return request(STATE, NULL, out) && array(out->data, "games") && array(out->data, "drives") &&
           !matches(out->data, "waiting", "shadowmount");
}

// manual/add only undoes an exclusion in Kraken. This is the dedicated,
// locally verified direct-image directory, never the downloads folder.
int km_scan_images(const char *folder) {
    sbuf b, out;
    sb_init(&b);
    sb_puts(&b, "{\"on\":true,\"path\":");
    sb_json_str(&b, folder);
    sb_puts(&b, "}");
    int ok = request(SCANPATH, b.data, &out);
    sb_free(&out);
    sb_free(&b);
    return ok;
}

int km_copy_start(const char *from, const char *home, const char *to, char *error, size_t len) {
    struct stat st;
    sbuf out;
    if (lstat(home, &st) && errno == ENOENT) {
        int ok = request(MKDIR, home, &out);
        sb_free(&out);
        if (!ok) {
            snprintf(error, len, "Kraken Mount could not create the homebrew folder.");
            return 0;
        }
    }
    if (lstat(home, &st) || !S_ISDIR(st.st_mode) || !lstat(to, &st) || errno != ENOENT) {
        snprintf(error, len, "Check the homebrew folder for an existing copy. Nothing was replaced.");
        return 0;
    }
    sbuf b;
    sb_init(&b);
    sb_puts(&b, "{\"op\":\"copy\",\"replace\":false,\"from\":");
    sb_json_str(&b, from);
    sb_puts(&b, ",\"to\":");
    sb_json_str(&b, to);
    sb_puts(&b, "}");
    int ok = request(COPY, b.data, &out);
    if (!ok) snprintf(error, len, "Kraken Mount could not start the copy. %.200s",
                      out.data ? out.data : "Check the Files tab before retrying.");
    sb_free(&out);
    sb_free(&b);
    return ok;
}

int km_copy_poll(const char *from, const char *to, km_copy *job, char *error, size_t len) {
    sbuf out;
    int result = KM_ERROR;
    if (!request(JOB, NULL, &out)) {
        snprintf(error, len, "Kraken Mount did not answer. Check the Files tab.");
    } else {
        const char *j = out.data;
        long long id = json_int(json_find(j, "id"), 0);
        if (id <= 0 || (job->id && job->id != id) || !matches(j, "op", "copy") ||
            !matches(j, "from", from) || !matches(j, "to", to)) {
            snprintf(error, len, "Kraken Mount no longer reports this copy. Check the destination.");
        } else {
            job->id = id;
            job->done = json_int(json_find(j, "done_bytes"), 0);
            job->total = json_int(json_find(j, "total_bytes"), 0);
            if (matches(j, "state", "running")) result = KM_WAIT;
            else if (matches(j, "state", "done")) result = KM_READY;
            else if (json_string(json_find(j, "error"), error, len) || !error[0])
                snprintf(error, len, "The copy stopped in Kraken Mount.");
        }
    }
    sb_free(&out);
    return result;
}

// Never infer readiness from a successful copy, rescan, or the presence of
// another source with the same title ID. Image rows expose the file in image,
// while path points at the transient mount directory.
int km_registered(const char *path, const char *tid, const char *version, char *why, size_t len) {
    sbuf out;
    int result = KM_WAIT;
    snprintf(why, len, "Waiting for Kraken Mount to register the title.");
    if (!km_state(&out)) {
        snprintf(why, len, "Waiting for Kraken Mount on port 8097.");
    } else {
        const char *body = out.data;
        if (flag(body, "paused") || flag(body, "scan_off")) {
            result = KM_PAUSED;
            snprintf(why, len, "%s", flag(body, "scan_off") ? "Resume scanning in Kraken Mount." :
                     "Close Debrid Manager and any running game so Kraken Mount can scan.");
        }
        for (const char *e = json_array_first(json_find(body, "games")); e; e = json_array_next(e)) {
            if (!matches(e, smp_image_name(path) ? "image" : "path", path)) continue;
            if (matches(e, "status", "duplicate") || matches(e, "status", "error")) {
                result = KM_ERROR;
                if (json_string(json_find(e, "error"), why, len) || !why[0])
                    snprintf(why, len, "Kraken Mount reported a duplicate or unreadable source.");
            } else if (matches(e, "status", "ready") && flag(e, "registered") && flag(e, "mounted") &&
                       flag(e, "source_present") && (!tid[0] || matches(e, "title_id", tid))) {
                char found[64] = "";
                if (!version[0] || (!json_string(json_find(e, "version"), found, sizeof found) && !ver_cmp(found, version)))
                    result = KM_READY;
            }
            break;
        }
    }
    sb_free(&out);
    return result;
}

// A package can be a live mount, even when it is also a perfectly valid
// installer input. Compare whole components, including case-insensitive USB.
static int under(const char *parent, const char *path) {
    size_t n = strlen(parent);
    while (n > 1 && parent[n - 1] == '/') n--;
    return n && !strncasecmp(parent, path, n) && (n == 1 || !path[n] || path[n] == '/');
}

static int touches(const char *path, const char *other) {
    return under(path, other) || under(other, path);
}

static int blocked(const char *path, const char *value) {
    char other[2048];
    if (json_string(value, other, sizeof other) || !other[0] || strlen(other) == sizeof other - 1) return 1;
    return touches(path, other);
}

static int listed(const char *path, const char *obj, const char *key, const char *field) {
    if (!array(obj, key)) return 1;
    for (const char *e = json_array_first(json_find(obj, key)); e; e = json_array_next(e))
        if (blocked(path, field ? json_find(e, field) : e)) return 1;
    return 0;
}

// Also cover not-yet-scanned sources. Kraken pauses scanning while a PPSA
// title is running. An empty scanpath setting means the built-in roots.
static int scan_risk(const char *path, const char *settings) {
    if (!array(settings, "scanpath")) return 1;
    if (json_array_first(json_find(settings, "scanpath"))) return listed(path, settings, "scanpath", NULL);
    char roots[66][300];
    int n = plat_roots(roots, 66);
    for (int i = 0; i < n; i++) {
        const char *root = roots[i];
        if (!under(root, path)) continue;
        const char *rel = path + strlen(root);
        if (under("/homebrew", rel) || under("/etaHEN/games", rel) || under("/krakenmount", rel)) return 1;
        if (strstr(root, "/usb") || strstr(root, "/ext")) {
            int depth = 0;
            for (const char *s = rel; *s; ++s) depth += *s == '/';
            if (depth <= 1 || depth < json_int(json_find(settings, "scan_depth"), 5)) return 1;
        }
    }
    return 0;
}

int km_can_remove(const char *path, char *why, size_t len) {
    sbuf b;
    int clear = 0;
    if (!km_state(&b)) goto done;
    for (const char *e = json_array_first(json_find(b.data, "games")); e; e = json_array_next(e)) {
        if (blocked(path, json_find(e, "path"))) goto done;
        const char *image = json_find(e, "image"), *backport = json_find(e, "backport");
        if ((image && *image != 'n' && blocked(path, image)) ||
            (backport && *backport != 'n' && blocked(path, backport))) goto done;
    }
    sb_free(&b);
    if (!request(SETTINGS, NULL, &b) || scan_risk(path, b.data)) goto done;
    sb_free(&b);
    if (!request(INSTALL, NULL, &b) || listed(path, b.data, "queue", NULL) ||
        listed(path, b.data, "kept", "path") || listed(path, b.data, "installable", "path")) goto done;
    const char *current = json_find(b.data, "current");
    if (!current || (*current != 'n' && blocked(path, json_find(current, "id")))) goto done;
    sb_free(&b);
    if (!request(JOB, NULL, &b)) goto done;
    if (!strcmp(b.data, "null") || matches(b.data, "state", "done") || matches(b.data, "state", "error") ||
        matches(b.data, "state", "cancelled")) clear = 1;
    else if (matches(b.data, "state", "running") && !blocked(path, json_find(b.data, "from")) &&
             !blocked(path, json_find(b.data, "to"))) clear = 1;
done:
    sb_free(&b);
    if (!clear) snprintf(why, len, "These files may be in use by Kraken Mount, so they were kept.");
    return clear;
}
