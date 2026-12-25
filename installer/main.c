// Debrid Manager's installer helper: makes the console's install call for the service and says how the install goes.
//
// The service (src/installer.c) sends this program to the payload loader on port 9021. It reads the service's port and a
// one-time key from a file in the service's data folder, attaches to the service on 127.0.0.1 and stays until that
// connection closes. It starts no other process, has one thread and writes no file.
//
// Lines, fields separated by tabs, after the HTTP answer to POST /api/installer/attach:
//   from the service: install id url name | follow id content_id type | cancel id content_id | done id
//   to the service:   accepted id content_id type | refused id code | cancelled id code
//                     status id word downloaded total copy_only copy_percent error   (once a second while following one)
// Codes and errors are eight hex digits. type: 0 a full game, 1 DLC, 2 an update.
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "console.h"

// The service looks for this in the file before it sends it: the number is the version of the messages above.
__attribute__((used)) static const char marker[] = "DM-PKG-INSTALLER/1";
#define PROTOCOL "1"

enum { LINE_MAX_BYTES = 8192, NAME_MAX_BYTES = 200, STATUS_EVERY_MS = 1000 };

static int g_sock = -1, g_port;
static inst_library g_lib;
static int g_lib_state = 1; // 1 not loaded yet, 0 ready, else why it could not be
static struct { char id[40], content_id[48]; int type; } g_follow; // id "" = none

static int every_ms(void) {
#ifdef DM_INSTALLER_FAKE
    const char *v = getenv("DM_FAKE_EVERY_MS");
    if (v && atoi(v) > 0) return atoi(v);
#endif
    return STATUS_EVERY_MS;
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int send_all(const char *p, size_t n) {
    while (n) {
        ssize_t k = send(g_sock, p, n, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        p += k, n -= (size_t)k;
    }
    return 0;
}

static void say(const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0 && n < (int)sizeof b) send_all(b, (size_t)n); // a closed connection is noticed by the next read
}

// "<port> <64 hex digits>": the file is removed as soon as it is read.
static int read_key(char key[65]) {
#ifdef DM_INSTALLER_FAKE
    const char *paths[] = {getenv("DM_INSTALLER_KEY")};
#else
    const char *paths[] = {"/data/debrid-manager/installer.key", "/data/torbox-ps5/installer.key"};
#endif
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
        int fd = paths[i] ? open(paths[i], O_RDONLY) : -1;
        if (fd < 0) continue;
        char b[128];
        ssize_t n = read(fd, b, sizeof b - 1);
        close(fd);
        unlink(paths[i]);
        if (n <= 0) continue;
        b[n] = 0;
        if (sscanf(b, "%d %64[0-9a-f]", &g_port, key) == 2 && strlen(key) == 64 && g_port > 0 && g_port < 65536) return 0;
    }
    return -1;
}

static int attach(const char *key) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)g_port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (g_sock < 0 || connect(g_sock, (struct sockaddr *)&a, sizeof a)) return -1;
    char body[160], rq[512];
    int k = snprintf(body, sizeof body, "v=" PROTOCOL "&key=%s&pid=%d", key, (int)getpid());
    int n = snprintf(rq, sizeof rq,
                     "POST /api/installer/attach HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-Debrid-Manager: 1\r\n"
                     "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s", g_port, k, body);
    if (send_all(rq, (size_t)n)) return -1;
    // The answer's headers, one byte at a time: what follows them is the service's first line.
    char head[2048];
    size_t got = 0;
    while (got + 1 < sizeof head) {
        if (recv(g_sock, head + got, 1, 0) != 1) return -1;
        head[++got] = 0;
        if (got >= 4 && !memcmp(head + got - 4, "\r\n\r\n", 4)) return strncmp(head, "HTTP/1.1 200 ", 13) ? -1 : 0;
    }
    return -1;
}

static int library(void) {
    if (g_lib_state == 1) g_lib_state = inst_library_open(&g_lib);
    return g_lib_state;
}

// Only packages the service itself serves: this program may do more than the one that asks it to.
static int own_url(const char *url) {
    char start[64];
    int n = snprintf(start, sizeof start, "http://127.0.0.1:%d/stream/", g_port);
    if (strncmp(url, start, (size_t)n)) return 0;
    for (const char *p = url; *p; p++)
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p == 0x7f) return 0;
    return 1;
}

static void cut_name(char *name) {
    size_t n = strlen(name);
    if (n <= NAME_MAX_BYTES) return;
    n = NAME_MAX_BYTES;
    while (n && ((unsigned char)name[n] & 0xc0) == 0x80) n--; // not in the middle of a letter
    name[n] = 0;
}

static void follow(const char *id, const char *content_id, int type) {
    snprintf(g_follow.id, sizeof g_follow.id, "%s", id);
    snprintf(g_follow.content_id, sizeof g_follow.content_id, "%s", content_id);
    g_follow.type = type;
}

static void do_install(const char *id, const char *url, char *name) {
    static inst_playgo playgo;
    if (!own_url(url)) {
        say("refused\t%s\t%08x\n", id, 0);
        return;
    }
    int rc = library();
    if (!rc) {
        inst_request rq;
        inst_answer an;
        memset(&rq, 0, sizeof rq);
        memset(&an, 0, sizeof an);
        memset(&playgo, 0, sizeof playgo);
        cut_name(name);
        rq.uri = url, rq.name = name;
        rq.ex_uri = rq.scenario = rq.content_id = rq.icon = "";
        rc = g_lib.install(&rq, &an, &playgo);
        if (!rc) {
            an.content_id[sizeof an.content_id - 1] = 0;
            say("accepted\t%s\t%s\t%d\n", id, an.content_id, (int)an.type);
            follow(id, an.content_id, (int)an.type);
            return;
        }
    }
    say("refused\t%s\t%08x\n", id, (unsigned)rc);
}

static void report(void) {
    inst_state st;
    memset(&st, 0, sizeof st);
    int rc = library();
    if (!rc && g_follow.type == INST_TYPE_UPDATE && g_lib.patch_status) {
        rc = g_lib.patch_status(g_follow.content_id, &st);
        st.word[sizeof st.word - 1] = 0;
        if (rc || !st.word[0] || !strcmp(st.word, "none")) { // the general record may know it all the same
            memset(&st, 0, sizeof st);
            rc = g_lib.status(g_follow.content_id, &st);
        }
    } else if (!rc) rc = g_lib.status(g_follow.content_id, &st);
    if (rc) {
        say("status\t%s\tunreadable\t0\t0\t0\t0\t%08x\n", g_follow.id, (unsigned)rc);
        return;
    }
    st.word[sizeof st.word - 1] = 0;
    for (char *p = st.word; *p; p++)
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p >= 0x7f) *p = '?';
    say("status\t%s\t%s\t%llu\t%llu\t%d\t%d\t%08x\n", g_follow.id, st.word[0] ? st.word : "none",
        (unsigned long long)st.downloaded, (unsigned long long)st.total, st.copy_only ? 1 : 0, (int)st.copy_percent,
        (unsigned)st.error);
}

static void handle(char *line) {
    char *f[4] = {"", "", "", ""}; // word, id and up to two more; what a message lacks stays empty
    int n = 0;
    for (char *p = line; p && n < 4; n++) {
        f[n] = p;
        p = strchr(p, '\t');
        if (p) *p++ = 0;
    }
    if (n < 2 || !f[1][0] || strlen(f[1]) >= sizeof g_follow.id) return;
    if (!strcmp(f[0], "install") && n == 4) do_install(f[1], f[2], f[3]);
    else if (!strcmp(f[0], "follow") && n == 4 && f[2][0]) follow(f[1], f[2], atoi(f[3]));
    else if (!strcmp(f[0], "cancel") && n == 3 && f[2][0]) {
        int rc = library();
        if (!rc) rc = g_lib.cancel ? g_lib.cancel(f[2]) : -1;
        g_follow.id[0] = 0;
        say("cancelled\t%s\t%08x\n", f[1], (unsigned)rc);
    } else if (!strcmp(f[0], "done") && !strcmp(f[1], g_follow.id)) g_follow.id[0] = 0;
}

int main(void) {
    static char line[LINE_MAX_BYTES];
    char key[65] = "", b[4096];
    signal(SIGPIPE, SIG_IGN);
    if (read_key(key) || attach(key)) return 1;
    memset(key, 0, sizeof key);
    size_t len = 0;
    int skip = 0; // inside a line that is too long: passed over up to its end
    int64_t next = 0;
    for (;;) {
        int wait = -1;
        if (g_follow.id[0] && g_follow.content_id[0]) {
            int64_t now = now_ms();
            if (now >= next) {
                report();
                next = now + every_ms();
            }
            wait = (int)(next - now);
        }
        struct pollfd p = {g_sock, POLLIN, 0};
        int r = poll(&p, 1, wait);
        if (r < 0 && errno != EINTR) return 1;
        if (r <= 0) continue;
        ssize_t n = recv(g_sock, b, sizeof b, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0; // the service is gone, or done with this helper
        for (ssize_t i = 0; i < n; i++) {
            if (b[i] != '\n') {
                if (len + 1 < sizeof line) line[len++] = b[i];
                else skip = 1;
                continue;
            }
            line[len] = 0;
            if (!skip) handle(line);
            len = 0, skip = 0;
        }
    }
}
