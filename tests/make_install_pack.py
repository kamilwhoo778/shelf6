#!/usr/bin/env python3
"""Makes a zip with things the install tests download, for tests/mock_smp.py to list.

    make_install_pack.py OUT.zip SPEC...

SPEC is comma separated:
    pkg,FILE,TITLE_ID,KIND,VERSION[,key=value...]   a package: first line "SMPMOCK {json}", then padding.
                                                    keys: size_bytes, content_id, title_name, has_icon (1)
    game,DIR,TITLE_ID,VERSION                       a game folder: eboot.bin, sce_sys/param.json, icon0/pic0/pic1.png, data.bin
    realgame,DIR,TITLE_ID,VERSION                   a game folder laid out like real games: eboot.bin, sce_module/libc.prx,
                                                    prx/eossdk-ps5-shipping.prx, a/b/c/x.sprx, sce_module/libfoo.prx.esbak,
                                                    data/blob.dat, sce_sys/param.json and icon0.png
    image,FILE                                      a disk image (100000 bytes)
    raw,FILE,SIZE                                   a file whose byte i is i % 251 (what tests/fake_loader.py checks)
    realpkg,FILE,TITLE_ID,KIND,VERSION[,content_id=..] a package with a real header and param.sfo (tests/make_console_records.py)
"""
import json
import os
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_console_records

PNG = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d4944415478da63f8cfc0f01f0005000201a5f64ad60000000049454e44ae426082")

with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_STORED) as z:
    for spec in sys.argv[2:]:
        kind, *a = spec.split(",")
        if kind == "pkg":
            f, tid, k, ver, *opts = a
            meta = {"title_id": tid, "title_name": "Game " + tid, "kind": k, "version": ver}
            for o in opts:
                key, val = o.split("=", 1)
                meta[key] = int(val) if val.isdigit() else val
            if meta.get("has_icon"):
                meta["has_icon"] = True
            head = b"SMPMOCK " + json.dumps(meta).encode() + b"\n"
            z.writestr(f, head + bytes(i % 251 for i in range(100000 - len(head))))
        elif kind == "game":
            d, tid, ver = a
            z.writestr(d + "/eboot.bin", b"ELF" * 100)
            z.writestr(d + "/sce_sys/param.json", json.dumps({"titleId": tid, "titleName": "Folder " + tid, "contentVersion": ver}))
            z.writestr(d + "/sce_sys/icon0.png", PNG)
            z.writestr(d + "/sce_sys/pic0.png", PNG + b"pic0")
            z.writestr(d + "/sce_sys/pic1.png", PNG + b"pic1")
            z.writestr(d + "/data.bin", bytes(i % 251 for i in range(300000)))
        elif kind == "realgame":
            d, tid, ver = a
            z.writestr(d + "/eboot.bin", b"ELF" * 100)
            z.writestr(d + "/sce_module/libc.prx", b"ELF" + b"libc" * 50)
            z.writestr(d + "/prx/eossdk-ps5-shipping.prx", b"ELF" + b"eossdk" * 50)
            z.writestr(d + "/a/b/c/x.sprx", b"ELF" + b"x" * 50)
            z.writestr(d + "/sce_module/libfoo.prx.esbak", b"a backup of a module, not a module")
            z.writestr(d + "/data/blob.dat", bytes(i % 251 for i in range(20000)))
            z.writestr(d + "/sce_sys/param.json", json.dumps({"titleId": tid, "titleName": "Real " + tid, "contentVersion": ver}))
            z.writestr(d + "/sce_sys/icon0.png", PNG)
        elif kind == "realpkg":
            f, tid, k, ver, *opts = a
            data, _ = make_console_records.real_pkg(tid, k, ver, dict(o.split("=", 1) for o in opts).get("content_id"))
            z.writestr(f, data)
        elif kind == "image":
            z.writestr(a[0], bytes(i % 251 for i in range(100000)))
        elif kind == "raw":
            z.writestr(a[0], bytes(i % 251 for i in range(int(a[1]))))
