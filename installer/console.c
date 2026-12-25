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

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    int rc = hex_env("DM_FAKE_INSTALL");
    if (rc) return rc;
    snprintf(an->content_id, sizeof an->content_id, "EP0001-TEST00001_00-0000000000000000");
    an->type = hex_env("DM_FAKE_TYPE");
    return 0;
}

static int fake_state(const char *list, int *at, inst_state *st) {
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
    return fake_state(getenv("DM_FAKE_STATUS"), &at, st);
}

static int fake_patch_status(const char *cid, inst_state *st) {
    static int at;
    called("patch_status %s", cid);
    const char *own = getenv("DM_FAKE_PATCH_STATUS");
    return fake_state(own ? own : getenv("DM_FAKE_STATUS"), &at, st);
}

static int fake_cancel(const char *cid) {
    called("cancel %s", cid);
    return 0;
}

int inst_library_open(inst_library *lib) {
    *lib = (inst_library){fake_initialize, fake_install, fake_status, fake_patch_status, fake_cancel};
    return lib->initialize();
}

#endif
