#!/usr/bin/env python3
"""Fixtures for the install host tests: packages with a real header (what the service reads without ShadowMountPlus)
and the console's own records the service reads to see what is installed (the app database and the install folders).

    make_console_records.py pkg OUT TITLE_ID KIND VERSION [content_id=...] [size=N]
        a .pkg with a package header and a param.sfo (kind base, patch or dlc); the bytes after them are i % 251
    make_console_records.py db OUT.db TITLE_ID=METADATA_PATH ...
        an app.db with tbl_contentinfo(titleId, contentId, titleName, metaDataPath) and one row for each argument
    make_console_records.py install USER_ROOT TITLE_ID KIND VERSION [content_id=...] [size=N] [junk=1]
        what the system leaves when it installs: USER_ROOT/app/<id>/app.pkg, USER_ROOT/patch/<id>/patch.pkg, or
        USER_ROOT/addcont/<id>/<label>/ with the DLC's package in it (the label is the end of the DLC's content id);
        junk=1: a DLC folder with a file that is not a package
"""
import os
import sqlite3
import struct
import sys

CATEGORY = {"base": "gd", "patch": "gp", "dlc": "ac"}


def sfo(values):
    keys, vals, entries = b"", b"", b""
    for k, v in values:
        data = v.encode() + b"\0"
        maxlen = (len(data) + 3) // 4 * 4
        entries += struct.pack("<HHIII", len(keys), 0x0204, len(data), maxlen, len(vals))
        keys += k.encode() + b"\0"
        vals += data + b"\0" * (maxlen - len(data))
    key_off = 20 + len(entries)
    return b"\0PSF" + struct.pack("<IIII", 0x101, key_off, key_off + len(keys), len(values)) + entries + keys + vals


def real_pkg(title_id, kind, version, content_id=None, size=70000):
    label = "DLCAAAAAAAAAAAAA" if kind == "dlc" else "FIXTURE000000000"
    cid = content_id or "UP0000-%s_00-%s" % (title_id, label)
    param = sfo([("TITLE_ID", title_id), ("TITLE", "Game " + title_id), ("CATEGORY", CATEGORY[kind]), ("APP_VER", version), ("CONTENT_ID", cid)])
    head = bytearray(0x200 + len(param))
    head[0:4] = bytes.fromhex("7f434e54")
    struct.pack_into(">I", head, 0x10, 1)        # entry count
    struct.pack_into(">I", head, 0x18, 0x100)    # entry table
    head[0x40:0x40 + len(cid)] = cid.encode()
    struct.pack_into(">I", head, 0x74, {"base": 0x1A, "patch": 0x20, "dlc": 0x1B}[kind])
    struct.pack_into(">I", head, 0x100, 0x1000)  # param.sfo
    struct.pack_into(">I", head, 0x110, 0x200)
    struct.pack_into(">I", head, 0x114, len(param))
    head[0x200:] = param
    body = bytes(i % 251 for i in range(len(head), max(size, len(head) + 1)))
    return bytes(head) + body, cid


def opts(args):
    return dict(a.split("=", 1) for a in args)


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "pkg":
        out, tid, kind, ver, *rest = sys.argv[2:]
        o = opts(rest)
        data, _ = real_pkg(tid, kind, ver, o.get("content_id"), int(o.get("size", 70000)))
        open(out, "wb").write(data)
    elif cmd == "db":
        out, *rows = sys.argv[2:]
        if os.path.exists(out):
            os.unlink(out)
        db = sqlite3.connect(out)
        db.execute("CREATE TABLE tbl_contentinfo (titleId TEXT, contentId TEXT, titleName TEXT, metaDataPath TEXT, installTime INTEGER, size INTEGER)")
        for r in rows:
            tid, meta = r.split("=", 1)
            db.execute("INSERT INTO tbl_contentinfo VALUES (?,?,?,?,0,0)", (tid, "UP0000-%s_00-FIXTURE000000000" % tid, "Game " + tid, meta))
        db.commit()
        db.close()
    elif cmd == "install":
        root, tid, kind, ver, *rest = sys.argv[2:]
        o = opts(rest)
        data, cid = real_pkg(tid, kind, ver, o.get("content_id"), int(o.get("size", 70000)))
        if kind == "dlc":
            d = os.path.join(root, "addcont", tid, cid[20:])
            os.makedirs(d, exist_ok=True)
            if o.get("junk"):
                open(os.path.join(d, "readme.txt"), "wb").write(b"not a package\n")
            else:
                open(os.path.join(d, "ac.pkg"), "wb").write(data)
        else:
            d = os.path.join(root, "app" if kind == "base" else "patch", tid)
            os.makedirs(d, exist_ok=True)
            open(os.path.join(d, "app.pkg" if kind == "base" else "patch.pkg"), "wb").write(data)
