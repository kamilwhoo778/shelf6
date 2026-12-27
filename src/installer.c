// The installer helper: finds it, sends it to the payload loader, and talks to it.
//
// The console's install call can hang for good, and this process must never be the one that hangs, so a small program of its
// own makes it (installer/). It is sent to the payload loader the first time an install needs it, reads a one-time key from
// a file in the data folder, attaches to this server (POST /api/installer/attach) and stays until the connection ends. The
// messages are lines with tabs between their fields; installer/main.c lists them.
#include "app.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define HELPER_FILE "assets/pkg-installer.elf"
#define HELPER_MARKER "DM-PKG-INSTALLER/1" // the number is the version of the messages: another one is another helper
#define HELPER_VERSION "1"
#define HELPER_MAX (8 << 20)
#define LOADER_PORT 9021

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static inst_events g_ev;
static int g_fd = -1;       // the attached helper's connection, -1 = none
static int g_pid;           // its process, as it said when it attached
static char g_key[65];      // the key that may attach now, "" = none may
static int g_starting;      // a thread is starting one: the others wait for it
// The PS5 can read hundreds of MB of package metadata before the install call returns.
// Only bytes delivered to the installer for this token renew its idle deadline.
static int64_t g_call_ms;
static char g_call_token[33];
static long long g_call_served;

static int setting(const char *name, int value) {
#ifndef __PROSPERO__
    const char *v = getenv(name); // host tests
    if (v && atoi(v) > 0) return atoi(v);
#endif
    return value;
}

static void key_path(char *out, size_t len) { snprintf(out, len, "%s/installer.key", plat_app_dir()); }

// ---------- finding it ----------

// The whole file, when it is a helper that speaks this version. NULL otherwise.
static char *read_helper(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    char *data = NULL;
    size_t got = 0;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= HELPER_MAX) data = malloc((size_t)st.st_size);
    while (data && got < (size_t)st.st_size) {
        ssize_t n = read(fd, data + got, (size_t)st.st_size - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    const size_t m = sizeof HELPER_MARKER; // with its end, so that version 1 is not found in version 10
    if (data && got == (size_t)st.st_size)
        for (size_t i = 0; i + m <= got; i++)
            if (data[i] == HELPER_MARKER[0] && !memcmp(data + i, HELPER_MARKER, m)) {
                *len = got;
                return data;
            }
    free(data);
    return NULL;
}

// In the app's own folder: the usual one, where ShadowMountPlus lists the app from, or on a drive.
static char *find_helper(size_t *len) {
    char path[1200], where[1024] = "";
    const char *brew = NULL;
#ifndef __PROSPERO__
    brew = getenv("DEBRID_HOMEBREW_DIR"); // host tests: a folder of their own
#endif
    snprintf(path, sizeof path, "%s/" APP_TITLE_ID "/" HELPER_FILE, brew && *brew ? brew : "/data/homebrew");
    char *data = read_helper(path, len);
    if (!data && smp_game_path(APP_TITLE_ID, where, sizeof where) == 1 && where[0]) {
        snprintf(path, sizeof path, "%s/" HELPER_FILE, where);
        data = read_helper(path, len);
    }
#ifdef __PROSPERO__
    for (int i = 0; !data && i < 10; i++) {
        snprintf(path, sizeof path, "/mnt/%s%d/homebrew/" APP_TITLE_ID "/" HELPER_FILE, i < 8 ? "usb" : "ext", i < 8 ? i : i - 8);
        data = read_helper(path, len);
    }
#endif
    if (data) plat_log("installer helper: %s", path);
    return data;
}

// ---------- starting it ----------

static int new_key(char out[65]) {
    unsigned char r[32];
    int f = open("/dev/urandom", O_RDONLY);
    ssize_t n = f >= 0 ? read(f, r, sizeof r) : -1;
    if (f >= 0) close(f);
    if (n != (ssize_t)sizeof r) return -1; // no guessable key instead
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", r[i]);
    return 0;
}

static int write_key(const char *key) {
    char path[600], line[96];
    key_path(path, sizeof path);
    unlink(path);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    int n = snprintf(line, sizeof line, "%d %s\n", httpd_port(), key);
    int ok = write(fd, line, (size_t)n) == n;
    close(fd);
    return ok ? 0 : -1;
}

static int send_to_loader(const char *data, size_t len) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)setting("DEBRID_LOADER_PORT", LOADER_PORT));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    if (connect(s, (struct sockaddr *)&a, sizeof a) || http_send_raw(s, data, len)) {
        close(s);
        return -1;
    }
    shutdown(s, SHUT_WR); // the loader reads up to the end of the stream, then starts it
    close(s);
    return 0;
}

static void wait_locked(int ms) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    long long us = tv.tv_usec + ms * 1000LL;
    struct timespec ts = {tv.tv_sec + (time_t)(us / 1000000), (long)(us % 1000000) * 1000};
    pthread_cond_timedwait(&g_cv, &g_lock, &ts);
}

static int start_helper(void) {
    size_t len = 0;
    char *data = find_helper(&len);
    if (!data) return INST_NO_HELPER;
    char key[65], path[600];
    key_path(path, sizeof path);
    if (new_key(key) || write_key(key)) {
        plat_log("installer helper: the key file could not be written: %s", strerror(errno));
        free(data);
        return INST_NO_ANSWER;
    }
    pthread_mutex_lock(&g_lock);
    memcpy(g_key, key, sizeof g_key);
    pthread_mutex_unlock(&g_lock);
    int rc = send_to_loader(data, len) ? INST_NO_LOADER : INST_READY;
    free(data);
    const int64_t until = plat_now_ms() + setting("DEBRID_INSTALL_ATTACH_MS", 10000);
    pthread_mutex_lock(&g_lock);
    while (rc == INST_READY && g_fd < 0) {
        int64_t left = until - plat_now_ms();
        if (left <= 0 || httpd_stopped()) rc = INST_NO_ANSWER;
        else wait_locked(left > 500 ? 500 : (int)left);
    }
    memset(g_key, 0, sizeof g_key); // used, or too late now
    pthread_mutex_unlock(&g_lock);
    unlink(path);
    if (rc) plat_log("installer helper: %s", rc == INST_NO_LOADER ? "no payload loader answers" : "sent, but it did not attach");
    return rc;
}

int inst_ready(char *why, size_t len) {
    static const char *const text[] = {
        "",
        "Update Debrid Manager to install directly.",
        "The payload loader (port 9021) is not running. Start it, or download the file instead.",
        "The installer helper did not start. Try again, or download the file instead.",
    };
    pthread_mutex_lock(&g_lock);
    while (g_starting && !httpd_stopped()) wait_locked(500);
    int rc = g_fd >= 0 ? INST_READY : -1;
    if (rc < 0) g_starting = 1;
    pthread_mutex_unlock(&g_lock);
    if (rc < 0) {
        rc = start_helper();
        pthread_mutex_lock(&g_lock);
        g_starting = 0;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_lock);
    }
    snprintf(why, len, "%s", text[rc]);
    return rc;
}

// ---------- talking to it ----------

static int say(const char *install_id, const char *line, size_t n) {
    pthread_mutex_lock(&g_lock);
    int rc = g_fd < 0 ? -1 : 0;
    if (!rc && install_id) {
        snprintf(g_call_token, sizeof g_call_token, "%s", install_id);
        g_call_ms = plat_now_ms();
        g_call_served = 0;
    }
    if (!rc && http_send_raw(g_fd, line, n)) rc = -1, g_call_ms = 0; // the thread that reads it notices the end
    pthread_mutex_unlock(&g_lock);
    return rc;
}

// A field holds no tab and no line end: they would make another message of it.
static void field(char *out, size_t len, const char *in) {
    snprintf(out, len, "%s", in);
    for (char *p = out; *p; p++)
        if ((unsigned char)*p < 0x20 || *p == 0x7f) *p = ' ';
}

int inst_install(const char *id, const char *url, const char *name) {
    char line[6000], shown[600];
    field(shown, sizeof shown, name);
    int n = snprintf(line, sizeof line, "install\t%s\t%s\t%s\n", id, url, shown);
    return n >= (int)sizeof line ? -1 : say(id, line, (size_t)n);
}

int inst_follow(const char *id, const char *content_id, int type) {
    char line[200];
    int n = snprintf(line, sizeof line, "follow\t%s\t%s\t%d\n", id, content_id, type);
    return n >= (int)sizeof line ? -1 : say(NULL, line, (size_t)n);
}

int inst_cancel(const char *id, const char *content_id) {
    char line[200];
    int n = snprintf(line, sizeof line, "cancel\t%s\t%s\n", id, content_id);
    return n >= (int)sizeof line ? -1 : say(NULL, line, (size_t)n);
}

int inst_done(const char *id) {
    char line[100];
    int n = snprintf(line, sizeof line, "done\t%s\n", id);
    return n >= (int)sizeof line ? -1 : say(NULL, line, (size_t)n);
}

static void call_returned(const char *id) {
    pthread_mutex_lock(&g_lock);
    if (!strcmp(id, g_call_token)) g_call_ms = 0;
    pthread_mutex_unlock(&g_lock);
}

static int call_idle(int limit_ms) {
    char token[33];
    pthread_mutex_lock(&g_lock);
    const int64_t last = g_call_ms;
    memcpy(token, g_call_token, sizeof token);
    pthread_mutex_unlock(&g_lock);
    if (!last) return 0;

    // Never hold the helper mutex while consulting the stream. An open socket or speculative
    // read-ahead alone cannot keep a wedged helper alive.
    stream_view view;
    const int found = stream_get(token, &view) == 0;
    const int64_t now = plat_now_ms();
    pthread_mutex_lock(&g_lock);
    int expired = 0;
    if (g_call_ms == last && !strcmp(g_call_token, token)) {
        if (found && view.served > g_call_served) {
            g_call_served = view.served;
            g_call_ms = now;
        }
        expired = now - g_call_ms > limit_ms;
    }
    pthread_mutex_unlock(&g_lock);
    return expired;
}

static void handle(char *line) {
    char *f[8];
    int n = 0;
    for (char *p = line; p && n < 8; n++) {
        f[n] = p;
        p = strchr(p, '\t');
        if (p) *p++ = 0;
    }
    if (!strcmp(f[0], "accepted") && n == 4) {
        call_returned(f[1]);
        if (g_ev.accepted) g_ev.accepted(f[1], f[2], atoi(f[3]));
    } else if (!strcmp(f[0], "refused") && n == 3) {
        call_returned(f[1]);
        if (g_ev.refused) g_ev.refused(f[1], (unsigned)strtoul(f[2], NULL, 16));
    } else if (!strcmp(f[0], "cancelled") && n == 3) {
        if (g_ev.cancelled) g_ev.cancelled(f[1], (unsigned)strtoul(f[2], NULL, 16));
    } else if (!strcmp(f[0], "status") && n == 8) {
        inst_status st;
        memset(&st, 0, sizeof st);
        snprintf(st.word, sizeof st.word, "%s", f[2]);
        st.downloaded = atoll(f[3]), st.total = atoll(f[4]);
        st.copy_only = atoi(f[5]), st.copy_percent = atoi(f[6]);
        st.error = (unsigned)strtoul(f[7], NULL, 16);
        if (g_ev.status) g_ev.status(f[1], &st);
    }
}

static int same_key(const char *a, const char *b) { // takes the same time wherever they differ
    unsigned char d = 0;
    for (int i = 0; i < 64; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}

void inst_attach(http_req *r) {
    char v[8] = "", key[80] = "", pid[16] = "";
    form_get(r->body, "v", v, sizeof v);
    form_get(r->body, "key", key, sizeof key);
    form_get(r->body, "pid", pid, sizeof pid);
    int fd = r->fd;
    pthread_mutex_lock(&g_lock);
    int ok = !strcmp(v, HELPER_VERSION) && strlen(key) == 64 && g_key[0] && same_key(key, g_key) && g_fd < 0;
    if (ok) {
        memset(g_key, 0, sizeof g_key); // once
        static const char head[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n";
        ok = !http_send_raw(fd, head, sizeof head - 1);
        if (ok) g_fd = fd, g_pid = atoi(pid), g_call_ms = 0;
        pthread_cond_broadcast(&g_cv);
    }
    pthread_mutex_unlock(&g_lock);
    memset(key, 0, sizeof key);
    if (!ok) {
        http_send(fd, 403, "text/plain", "not allowed", 11, NULL);
        return;
    }
    plat_log("installer helper: attached (process %d)", atoi(pid));

    const int call_limit = setting("DEBRID_INSTALL_CALL_MS", 60000);
    char b[2048], line[1024];
    size_t len = 0;
    int hung = 0;
    while (!httpd_stopped()) {
        hung = call_idle(call_limit);
        if (hung) break;
        struct pollfd p = {fd, POLLIN, 0};
        int k = poll(&p, 1, 250);
        if (k < 0 && errno != EINTR) break;
        if (k <= 0) continue;
        ssize_t n = recv(fd, b, sizeof b, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; i++) {
            if (b[i] != '\n') {
                if (len + 1 < sizeof line) line[len++] = b[i];
                continue;
            }
            line[len] = 0;
            handle(line);
            len = 0;
        }
    }
    pthread_mutex_lock(&g_lock);
    int helper = g_pid;
    g_fd = -1, g_pid = 0, g_call_ms = 0;
    pthread_mutex_unlock(&g_lock);
    if (hung) {
        // It is still attached, so the process it named when it attached is still that process
        plat_log("installer helper: no installer read progress for %d s: ending the install call (process %d)", call_limit / 1000, helper);
        if (helper > 1 && helper != (int)getpid()) kill(helper, SIGKILL);
    } else plat_log("installer helper: gone");
    if (!httpd_stopped() && g_ev.lost) g_ev.lost(hung);
}

void inst_init(const inst_events *ev) {
    g_ev = *ev;
    char path[600];
    key_path(path, sizeof path);
    unlink(path); // left by a service that ended while it started one
}
