// The console's install library, loaded while running: a program that is linked to it does not start on firmware 12.70 and
// later. With DM_INSTALLER_FAKE this is a stand-in for tests on a computer (tests/test_pkg_installer.py).
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#include "console.h"

#ifndef DM_INSTALLER_FAKE

#include <unistd.h>
#include <ps5/kernel.h>

int sceUserServiceInitialize(void *);
int sceKernelLoadStartModule(const char *, size_t, const void *, unsigned, void *, int *);

int inst_library_open(inst_library *lib) {
    sceUserServiceInitialize(NULL); // an error means it already runs
    int h = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
    if (h < 0) return h;
#define FIND(field, name) lib->field = (void *)kernel_dynlib_dlsym(getpid(), (uint32_t)h, "sceAppInstUtil" name)
    FIND(initialize, "Initialize");
    FIND(install, "InstallByPackage");
    FIND(status, "GetInstallStatus");
    FIND(patch_status, "GetPatchInstallStatus");
    FIND(cancel, "CancelInstall");
#undef FIND
    if (!lib->initialize || !lib->install || !lib->status) return -1;
    return lib->initialize();
}

#else

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

// DM_FAKE_CONSOLE is a port where tests/fake_loader.py answers for the console: one line asked, one line back, whose first
// field is the call's result in hex. Without it the DM_FAKE_ settings answer. 1 when it answered; rest gets what follows.
static int ask(char *rest, size_t len, int *rc, const char *fmt, ...) {
    const char *port = getenv("DM_FAKE_CONSOLE");
    if (!port) return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)atoi(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    *rc = -1;
    rest[0] = 0;
    if (connect(s, (struct sockaddr *)&a, sizeof a) == 0) {
        char b[8192];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        send(s, b, (size_t)n, 0);
        size_t got = 0;
        ssize_t k;
        while (got + 1 < sizeof b && (k = recv(s, b + got, sizeof b - 1 - got, 0)) > 0) got += (size_t)k;
        b[got] = 0;
        b[strcspn(b, "\n")] = 0;
        char *tab = strchr(b, '\t');
        if (got) *rc = (int)strtoul(b, NULL, 16);
        if (tab) snprintf(rest, len, "%s", tab + 1);
    }
    close(s);
    return 1;
}

static void called(const char *fmt, ...) {
    const char *path = getenv("DM_FAKE_CALLS");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int hex_env(const char *name) {
    const char *v = getenv(name);
    return v ? (int)strtoul(v, NULL, 16) : 0;
}

static int fake_initialize(void) { return 0; }

static int fake_install(inst_request *rq, inst_answer *an, inst_playgo *pg) {
    (void)pg;
    called("install %s %s", rq->uri, rq->name);
    for (int i = 0; i < 8; i++)
        if (rq->rest[i]) return (int)0x80B2116F;
    char rest[256];
    int rc;
    if (ask(rest, sizeof rest, &rc, "install\t%s\t%s\n", rq->uri, rq->name)) {
        if (!rc) sscanf(rest, "%47[^\t]\t%d", an->content_id, &an->type);
        return rc;
    }
    rc = hex_env("DM_FAKE_INSTALL");
    if (rc) return rc;
    snprintf(an->content_id, sizeof an->content_id, "EP0001-TEST00001_00-0000000000000000");
    an->type = hex_env("DM_FAKE_TYPE");
    return 0;
}

static int fake_state(const char *cid, const char *list, int *at, inst_state *st) {
    char rest[256];
    int rc;
    if (ask(rest, sizeof rest, &rc, "status\t%s\n", cid)) {
        if (rc) return rc;
        list = rest, *at = 0;
    }
    if (hex_env("DM_FAKE_STATUS_RC")) return hex_env("DM_FAKE_STATUS_RC");
    if (!list) list = "playable:10:10:0:0:0";
    const char *p = list;
    for (int i = 0; i < *at && strchr(p, ','); i++) p = strchr(p, ',') + 1;
    ++*at;
    unsigned long long down = 0, total = 0;
    unsigned copy = 0, percent = 0, error = 0;
    sscanf(p, "%15[^:]:%llu:%llu:%u:%u:%x", st->word, &down, &total, &copy, &percent, &error);
    st->downloaded = down, st->total = total;
    st->copy_only = (uint8_t)copy, st->copy_percent = (int32_t)percent, st->error = (int32_t)error;
    return 0;
}

static int fake_status(const char *cid, inst_state *st) {
    static int at;
    called("status %s", cid);
    return fake_state(cid, getenv("DM_FAKE_STATUS"), &at, st);
}

static int fake_patch_status(const char *cid, inst_state *st) {
    static int at;
    called("patch_status %s", cid);
    const char *own = getenv("DM_FAKE_PATCH_STATUS");
    return fake_state(cid, own ? own : getenv("DM_FAKE_STATUS"), &at, st);
}

static int fake_cancel(const char *cid) {
    called("cancel %s", cid);
    char rest[64];
    int rc;
    return ask(rest, sizeof rest, &rc, "cancel\t%s\n", cid) ? rc : 0;
}

int inst_library_open(inst_library *lib) {
    *lib = (inst_library){fake_initialize, fake_install, fake_status, fake_patch_status, fake_cancel};
    return lib->initialize();
}

#endif
