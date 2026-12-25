// The parts of the console's install library (libSceAppInstUtil) that the helper uses: its functions and the layout of
// the blocks they read and write. The sizes and offsets are facts about the console's library, checked on firmware 13.60.
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DM_INSTALLER_CONSOLE_H
#define DM_INSTALLER_CONSOLE_H

#include <stddef.h>
#include <stdint.h>

// What to install. The console reads the eight bytes after `icon` as well: anything but zero there makes it take the package
// for an update and refuse it (0x80B2116F), so the block is always the whole 0x70 bytes, zeroed.
typedef struct {
    const char *uri, *ex_uri, *scenario, *content_id, *name, *icon;
    uint64_t rest[8];
} inst_request;
_Static_assert(sizeof(inst_request) == 0x70, "install request");

enum { INST_TYPE_BASE = 0, INST_TYPE_DLC = 1, INST_TYPE_UPDATE = 2 };
typedef struct {
    char content_id[48];
    int32_t type, platform;
} inst_answer;
_Static_assert(sizeof(inst_answer) == 0x38, "install answer");

// The console fills 0x2708 bytes. Nothing in them is used here; the room to spare is for a firmware that writes more.
typedef struct { uint8_t bytes[0x4000]; } inst_playgo;

typedef struct {
    char word[16], source[8];
    uint32_t remaining;
    uint64_t downloaded, first_part, total;
    uint32_t promoted;
    uint8_t unknown[100];
    int32_t error, error_version;
    char error_text[512], error_type[9];
    char patch_version[12];
    int32_t copy_percent;
    uint8_t copy_only;
    uint8_t spare[0x140];
} inst_state;
_Static_assert(offsetof(inst_state, downloaded) == 0x20, "status: downloaded");
_Static_assert(offsetof(inst_state, total) == 0x30, "status: total");
_Static_assert(offsetof(inst_state, error) == 0xa0, "status: error");
_Static_assert(offsetof(inst_state, copy_percent) == 0x2c0, "status: copy percent");
_Static_assert(offsetof(inst_state, copy_only) == 0x2c4, "status: copy only");

typedef struct {
    int (*initialize)(void);
    int (*install)(inst_request *, inst_answer *, inst_playgo *);
    int (*status)(const char *content_id, inst_state *);
    int (*patch_status)(const char *content_id, inst_state *);
    int (*cancel)(const char *content_id);
} inst_library;

// Loads the library and starts the install service: 0, or the console's error code.
int inst_library_open(inst_library *lib);

#endif
