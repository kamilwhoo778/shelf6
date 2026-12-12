#!/usr/bin/env python3
"""Builds title packages (PPSA97630.zip) for the host tests.

    make_title_zip.py OUT.zip KIND [VERSION]

KIND: good (a title with a set-uid entry), traversal (an entry named PPSA97630/../evil), absolute, symlink,
wrongid (param.json names another title), noeboot, noparam, outside (an entry not under PPSA97630/),
badversion (the package says 01.000.000, whatever the release is), huge (two entries that declare 3 GiB each),
noexec (eboot.bin and the modules are stored without an execute bit, as an older build made them),
packaged (a title folder laid out like the one title/tools/build-mac.sh builds, packed by tools/package_title.py:
the package ./build.sh title makes).
VERSION is the contentVersion, default 09.009.009.
"""
import json
import os
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import title_fixture

out, kind = sys.argv[1], sys.argv[2]
version = sys.argv[3] if len(sys.argv) > 3 else "09.009.009"
if kind == "packaged":
    with tempfile.TemporaryDirectory() as tmp:
        title_fixture.package(title_fixture.make_dist(tmp, version), out, title_fixture.display(version))
    sys.exit(0)
if kind == "badversion":
    version = "01.000.000"
title_id = "PPSA97630" if kind != "wrongid" else "PPSA00000"
param = json.dumps({"titleId": title_id, "contentVersion": version, "titleName": "Debrid Manager"})


def add(z, name, data, mode=0o100644, link=False):
    info = zipfile.ZipInfo(name)
    info.create_system = 3
    info.external_attr = (mode & 0xFFFF) << 16
    z.writestr(info, data)


with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    add(z, "PPSA97630/", b"", 0o040755)
    if kind != "noeboot":
        add(z, "PPSA97630/eboot.bin", b"\x7fELF" + b"new title " * 200, 0o100644 if kind == "noexec" else 0o104755)  # set-uid on purpose
    if kind != "noparam":
        add(z, "PPSA97630/sce_sys/param.json", param.encode())
    add(z, "PPSA97630/assets/dm/hello.txt", b"hello from " + version.encode())
    add(z, "PPSA97630/shaders/a.spv", bytes(range(256)) * 40)
    if kind == "noexec":
        add(z, "PPSA97630/sce_module/libc.prx", b"\x7fELF" + b"prx " * 50, 0o100644)
        add(z, "PPSA97630/sce_module/Upper.SPRX", b"\x7fELF" + b"sprx " * 50, 0o100600)
        add(z, "PPSA97630/assets/tool.elf", b"\x7fELF" + b"elf " * 50, 0o100644)
        add(z, "PPSA97630/assets/Tool.SELF", b"\x7fELF" + b"self " * 50, 0o100644)
        add(z, "PPSA97630/sce_module/libfoo.prx.esbak", b"a backup, not a module\n", 0o100644)
        add(z, "PPSA97630/assets/notes.txt", b"notes\n", 0o100644)
        add(z, "PPSA97630/assets/eboot.bin.txt", b"not the eboot\n", 0o100644)
        add(z, "PPSA97630/assets/run.sh", b"#!/bin/sh\n", 0o100755)  # the package's own x bit is kept
    if kind == "traversal":
        add(z, "PPSA97630/../evil.txt", b"escaped")
    if kind == "absolute":
        add(z, "/tmp/evil-absolute.txt", b"escaped")
    if kind == "symlink":
        add(z, "PPSA97630/assets/link", b"/etc/passwd", 0o120777)
    if kind == "outside":
        add(z, "OTHER/file.txt", b"x")
    if kind == "huge":
        for n in ("big1.bin", "big2.bin"):
            info = zipfile.ZipInfo("PPSA97630/" + n)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            info.compress_type = zipfile.ZIP_STORED
            z.writestr(info, b"x")

if kind == "huge":
    # Both headers of two entries say 3 GiB each (more than the 4 GiB the whole package may unpack to).
    import struct
    data = bytearray(open(out, "rb").read())
    for sig, size_at, name_at, name_len_at in ((b"PK\x03\x04", 22, 30, 26), (b"PK\x01\x02", 24, 46, 28)):
        pos = 0
        while True:
            pos = data.find(sig, pos)
            if pos < 0:
                break
            n = struct.unpack_from("<H", data, pos + name_len_at)[0]
            if bytes(data[pos + name_at:pos + name_at + n]).startswith(b"PPSA97630/big"):
                struct.pack_into("<I", data, pos + size_at, 3 << 30)
            pos += 4
    open(out, "wb").write(data)
