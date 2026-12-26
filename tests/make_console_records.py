#!/usr/bin/env python3
"""Fixtures for the install host tests: packages with a real header (what the service reads without ShadowMountPlus)
and the console's own records the service reads to see what is installed (the app database and the install folders).

    make_console_records.py pkg OUT TITLE_ID KIND VERSION [content_id=...] [size=N]
        a .pkg with a package header and a param.sfo (kind base, patch or dlc); the bytes after them are i % 251
    make_console_records.py pkg5 OUT TITLE_ID KIND VERSION END
        a .pkg as those for the PS5 are, with a zip at its end (END: table, plain, huge or cut, see ps5_pkg below)
    make_console_records.py pkgvariant OUT NAME
        a package built another way, for the package reader's own tests (see VARIANTS below)
    make_console_records.py db OUT.db TITLE_ID=METADATA_PATH ...
        an app.db with tbl_contentinfo(titleId, contentId, titleName, metaDataPath) and one row for each argument
    make_console_records.py install USER_ROOT TITLE_ID KIND VERSION [content_id=...] [size=N] [junk=1]
        what the system leaves when it installs: USER_ROOT/app/<id>/app.pkg, USER_ROOT/patch/<id>/patch.pkg, or
        USER_ROOT/addcont/<id>/<label>/ with the DLC's package in it (the label is the end of the DLC's content id);
        junk=1: a DLC folder with a file that is not a package
"""
import io
import os
import sqlite3
import struct
import sys
import zipfile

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


FULL_SIZE = 0x430  # what the header says the whole package measures (checked against packages for the PS4)


def real_pkg(title_id, kind, version, content_id=None, size=70000, full=None):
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
    data = bytearray(bytes(head) + body)
    if len(data) >= FULL_SIZE + 8:
        struct.pack_into(">Q", data, FULL_SIZE, full or len(data))
    return bytes(data), cid


def pkg_image(cid, ctype, flags, param, wrap=None, entry_count=1, table_pos=0x100, sfo_pos=0x200, sfo_size=None, entry_id=0x1000):
    """A package with the header fields given. wrap: None, "wrapped" (outer magic, inner position at 0x58) or "delta"
    (outer magic, position at 0x30); the inner header then starts at 0x200 and every offset is relative to it."""
    head = bytearray(0x200 + len(param))
    head[0:4] = bytes.fromhex("7f434e54")
    struct.pack_into(">I", head, 0x10, entry_count)
    struct.pack_into(">I", head, 0x18, table_pos)
    head[0x40:0x40 + len(cid)] = cid.encode()
    struct.pack_into(">I", head, 0x74, ctype)
    struct.pack_into(">I", head, 0x78, flags)
    if table_pos + 0x20 <= len(head):
        struct.pack_into(">I", head, table_pos, entry_id)
        struct.pack_into(">I", head, table_pos + 0x10, sfo_pos)
        struct.pack_into(">I", head, table_pos + 0x14, len(param) if sfo_size is None else sfo_size)
    head[0x200:] = param
    body = bytes(head) + bytes(range(251)) * 4
    if wrap is None:
        return body
    outer = bytearray(0x200)
    outer[0:4] = bytes.fromhex("7f464948" if wrap == "wrapped" else "7f4c4948")
    struct.pack_into("<Q", outer, 0x58 if wrap == "wrapped" else 0x30, 0x200)
    return bytes(outer) + body


BLOCK = 65536  # a package for the PS5 has one checksum of four bytes for each block before the zip at its end


def ps5_pkg(title_id, kind, version, size=200000, end="table"):
    """A package as the PS5's own ones are: the header in an outer container, and at the very end a zip whose last file is the
    table of checksums. end: "table", "plain" (a zip without the table), "huge" (a table that is larger than one can
    be) or "cut" (the last bytes are missing, and with them the list of what the zip holds). Returns the package, its content id and the table (None when it has none to find).
    The numbers in the table stand for themselves: they are no real checksums."""
    label = "DLCAAAAAAAAAAAAA" if kind == "dlc" else "FIXTURE000000000"
    cid = "UP0000-%s_00-%s" % (title_id, label)
    param = sfo([("TITLE_ID", title_id), ("TITLE", "Game " + title_id), ("CATEGORY", CATEGORY[kind]), ("APP_VER", version), ("CONTENT_ID", cid)])
    data = bytearray(pkg_image(cid, {"base": 0x1A, "patch": 0x20, "dlc": 0x1B}[kind], 0, param, wrap="wrapped"))
    blocks = max(size, len(data)) // BLOCK + 1
    data += (bytes(range(251)) * (blocks * BLOCK // 251 + 1))[: blocks * BLOCK - len(data)]
    table = b"".join(struct.pack("<I", (i + 1) * 2654435761 & 0xFFFFFFFF) for i in range(blocks))
    end_zip = io.BytesIO()
    with zipfile.ZipFile(end_zip, "w", zipfile.ZIP_STORED) as z:
        z.writestr("common/etc/playgo-chunk.dat", bytes(range(200)) * 3)
        if end != "plain":
            z.writestr("config/%s/playgo-chunk.crc" % cid, table * 100 if end == "huge" else table)
    data += end_zip.getvalue()
    if end == "cut":
        del data[-100:]
    return bytes(data), cid, table if end == "table" else None


def variants():
    cid = "UP0000-PPSA86001_00-FIXTURE000000000"

    def param(category, extra=()):
        vals = [("TITLE_ID", "PPSA86001"), ("TITLE", "Game PPSA86001"), ("APP_VER", "01.000"), ("CONTENT_ID", cid)]
        if category:
            vals.append(("CATEGORY", category))
        return sfo(vals + list(extra))

    plain = param("gd")
    return {
        # a header wrapped in an outer container (inner position at 0x58), and in a delta container (position at 0x30)
        "wrapped": pkg_image(cid, 0x1A, 0, plain, wrap="wrapped"),
        "wrapped_dlc": pkg_image(cid, 0x1B, 0, param("ac"), wrap="wrapped"),
        "delta": pkg_image(cid, 0x1A, 0, param(None), wrap="delta"),
        # the category decides when there is one; the content type and flags decide when there is none
        "cat_beats_type": pkg_image(cid, 0x1A, 0, param("gp")),
        "cat_beats_flags": pkg_image(cid, 0x1A, 0x40100000, param("gd")),
        "cat_dlc_over_base_type": pkg_image(cid, 0x1A, 0, param("ac")),
        "type_base": pkg_image(cid, 0x26, 0, param(None)),
        "type_dlc": pkg_image(cid, 0x21, 0, param(None)),
        "flags_patch": pkg_image(cid, 0x1A, 0x00100000, param(None)),
        "flags_patch_low": pkg_image(cid, 0x1A, 0x40000000, param(None)),
        "unknown_category_uses_type": pkg_image(cid, 0x1B, 0, param("zz")),
        "unknown_type": pkg_image(cid, 0x99, 0, param(None)),
        "ps5_patch_category": pkg_image(cid, 0x1A, 0, param("ps5dp")),
        # no param.sfo entry: the title id comes from the content id, the kind from the content type
        "no_sfo": pkg_image(cid, 0x1B, 0, b"", entry_id=0x1234),
        # damaged ones: every one of them is refused
        "truncated_header": pkg_image(cid, 0x1A, 0, plain)[:0x40],
        "truncated_wrapped": pkg_image(cid, 0x1A, 0, plain, wrap="wrapped")[:0x300],
        "entry_table_out": pkg_image(cid, 0x1A, 0, plain, table_pos=0x7FFFFF00),
        "entry_count_huge": pkg_image(cid, 0x1A, 0, plain, entry_count=0x7FFFFFFF),
        "sfo_pos_out": pkg_image(cid, 0x1A, 0, plain, sfo_pos=0x10000000),
        "sfo_size_out": pkg_image(cid, 0x1A, 0, plain, sfo_size=0x100000),
        "sfo_bad_magic": pkg_image(cid, 0x1A, 0, b"XXXX" + plain[4:]),
        "sfo_value_out": pkg_image(cid, 0x1A, 0, plain[:0x14] + struct.pack("<HHIII", 0, 0x0204, 0x10000, 0x10000, 0) + plain[0x24:]),
        "wrapped_inner_out": pkg_image(cid, 0x1A, 0, plain, wrap="wrapped")[:0x100],  # the inner header is past the end
        "wrong_magic": b"\x7fELF" + bytes(0x400),
        "empty": b"",
    }


def opts(args):
    return dict(a.split("=", 1) for a in args)


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "pkg":
        out, tid, kind, ver, *rest = sys.argv[2:]
        o = opts(rest)
        data, _ = real_pkg(tid, kind, ver, o.get("content_id"), int(o.get("size", 70000)))
        open(out, "wb").write(data)
    elif cmd == "pkg5":
        out, tid, kind, ver, end = sys.argv[2:7]
        open(out, "wb").write(ps5_pkg(tid, kind, ver, end=end)[0])
    elif cmd == "pkgvariant":
        out, name = sys.argv[2:4]
        open(out, "wb").write(variants()[name])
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
        # the copy the console keeps can be smaller than its header says
        data, cid = real_pkg(tid, kind, ver, o.get("content_id"), int(o.get("size", 70000)), full=5000000)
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
