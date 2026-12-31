#!/usr/bin/env python3
"""Packs the built title folder into the release's PPSA98476.zip and its .sha256.

    package_title.py DIST_FOLDER OUT.zip --version X.Y.Z

DIST_FOLDER is title/dist/PPSA98476 (what title/tools/build-mac.sh builds). The zip is exactly what the service's title
update (src/titleupdate.c) accepts: every entry under PPSA98476/, folders included, no links, no odd names, a non-empty
eboot.bin and an sce_sys/param.json that names PPSA98476 and the release's version. Modes do not depend on the build
output: folders and the files the console executes (eboot.bin, *.prx, *.sprx, *.elf, *.self) are stored 0755, every other
file 0644. The zip is read back to check that.
It also refuses what a release must never carry (test output, screenshots, klog, .env, shader caches), and a file that tells who
built it: a path under a home folder, or a GitHub address of this project other than its own (a copy under another account).

OUT.zip.sha256 holds "<sha256>  PPSA98476.zip", the form the release publishes and the service reads.
The zip is read back and compared with the folder before it is kept.
"""
import argparse
import hashlib
import json
import os
import re
import stat
import struct
import sys
import time
import zipfile
from pathlib import Path

TITLE_ID = "PPSA98476"
# The limits src/titleupdate.c enforces, with room to spare
MAX_ZIP_BYTES = 2 << 30
MAX_UNPACKED_BYTES = 4 << 30
MAX_ENTRIES = 20000
MAX_NAME = 600
NEVER = ("test-run.txt", "test-results.txt", "screenshots", "klog", ".env", "radv-shader-cache")
SKIPPED = (".DS_Store",)
PRIVATE = ((re.compile(rb"/Users/[^/\x00-\x20]+/|" + re.escape(str(Path.home()).encode()) + rb"(?![^/\x00-\x20])"),
            "a path of the computer it was built on"),
           (re.compile(rb"github\.com[/:](?!johninnl-mirror/debrid-manager(?![\w-]))[^/\s\x00]+/debrid-manager(?:-ps5)?(?![\w-])", re.I),
            "another GitHub address of this project"))
EXECUTABLE = (".prx", ".sprx", ".elf", ".self")
REQUIRED = ("eboot.bin", "sce_sys/param.json", "assets/debrid-manager.elf", "assets/pkg-installer.elf",
            "assets/dm/release-notes.txt")
ELVES = ("assets/debrid-manager.elf", "assets/pkg-installer.elf")  # the service, and the installer helper it starts


def fail(message):
    sys.exit(f"package_title.py: {message}")


def plays_on_the_home_screen(data):
    """Is this the music the PS5's home screen plays? At most 2 MiB of ATRAC9 at 48 kHz in stereo, with one loop."""
    if len(data) > 2 << 20 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        return False
    chunks, at = {}, 12
    while at + 8 <= len(data):
        size = struct.unpack_from("<I", data, at + 4)[0]
        chunks[data[at:at + 4]] = data[at + 8:at + 8 + size]
        at += 8 + size + (size & 1)
    fmt, loop = chunks.get(b"fmt ", b""), chunks.get(b"smpl", b"")
    return (len(fmt) >= 40 and struct.unpack_from("<HHI", fmt) == (0xFFFE, 2, 48000) and
            fmt[24:40] == bytes.fromhex("d242e147ba368d4d88fc61654f8c836c") and
            len(loop) >= 60 and struct.unpack_from("<I", loop, 28)[0] == 1 and bool(chunks.get(b"data")))


def display_version(content_version):
    """02.000.000 -> 2.0.0 (the form the release tag takes)."""
    parts = content_version.split(".")
    if len(parts) != 3 or not all(p.isdigit() for p in parts):
        return ""
    return ".".join(str(int(p)) for p in parts)


def zip_mode(name):
    """0755 for what the console executes (a FreeBSD exec refuses a file without an x bit), else 0644."""
    base = name.rsplit("/", 1)[-1].lower()
    return 0o755 if base == "eboot.bin" or base.endswith(EXECUTABLE) else 0o644


def safe_name(name):
    if name.startswith("/") or "\\" in name or len(name) > MAX_NAME or any(ord(c) < 0x20 or ord(c) == 0x7F for c in name):
        return False
    return all(part not in ("", ".", "..") for part in name.rstrip("/").split("/"))


def collect(folder):
    entries = []
    for path in sorted(folder.rglob("*")):
        rel = path.relative_to(folder).as_posix()
        if path.name in SKIPPED:
            continue
        if any(part in NEVER for part in rel.split("/")):
            fail(f"{rel} must not be in a release")
        if path.is_symlink():
            fail(f"{rel} is a link, which the title update refuses")
        if not (path.is_dir() or path.is_file()):
            fail(f"{rel} is not a plain file or folder")
        name = f"{TITLE_ID}/{rel}"
        if not safe_name(name):
            fail(f"{rel} has a name the title update refuses")
        if path.is_file():
            data = path.read_bytes()
            for pattern, what in PRIVATE:
                if pattern.search(data):
                    fail(f"{rel} holds {what}")
        entries.append((path, name))
    return entries


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder")
    ap.add_argument("out")
    ap.add_argument("--version", required=True, help="the release's version, for example 2.0.0")
    args = ap.parse_args()
    folder, out = Path(args.folder).resolve(), Path(args.out)
    if folder.name != TITLE_ID or not folder.is_dir():
        fail(f"{args.folder} is not the {TITLE_ID} folder")

    for rel in REQUIRED:
        path = folder / rel
        if not path.is_file() or path.stat().st_size <= 0:
            fail(f"{rel} is missing or empty")
    for rel in ELVES:
        with open(folder / rel, "rb") as f:
            if f.read(4) != b"\x7fELF":
                fail(f"{rel} is not an ELF file")
    if (folder / "sce_sys/snd0.at9").is_file() and not plays_on_the_home_screen((folder / "sce_sys/snd0.at9").read_bytes()):
        fail("sce_sys/snd0.at9 is not what the PS5 takes (title/tools/make-home-music.py makes it)")
    param = json.loads((folder / "sce_sys/param.json").read_text(encoding="utf-8"))
    if param.get("titleId") != TITLE_ID:
        fail(f"sce_sys/param.json is for {param.get('titleId')!r}, not {TITLE_ID}")
    have = display_version(str(param.get("contentVersion", "")))
    if not re.fullmatch(r"\d+\.\d+\.\d+", args.version) or have != args.version:
        fail(f"sce_sys/param.json says version {have or 'none'}, the release is {args.version}")

    entries = collect(folder)
    if len(entries) + 1 > MAX_ENTRIES:
        fail("the title has too many files")
    unpacked = sum(p.stat().st_size for p, _ in entries if p.is_file())
    if unpacked > MAX_UNPACKED_BYTES:
        fail("the title unpacks to more than 4 GiB")
    newest = max((p.stat().st_mtime for p, _ in entries), default=0)
    when = max(int(os.environ.get("SOURCE_DATE_EPOCH", newest)), 315532800)  # a zip cannot say 1970
    stamp = time.gmtime(when)[:6]

    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + ".part")
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        root = zipfile.ZipInfo(TITLE_ID + "/", stamp)
        root.external_attr = (stat.S_IFDIR | 0o755) << 16
        z.writestr(root, b"")
        for path, name in entries:
            if path.is_dir():
                info = zipfile.ZipInfo(name + "/", stamp)
                info.external_attr = (stat.S_IFDIR | 0o755) << 16
                z.writestr(info, b"")
            else:
                info = zipfile.ZipInfo(name, stamp)
                info.create_system = 3
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = (stat.S_IFREG | zip_mode(name)) << 16
                with open(path, "rb") as src, z.open(info, "w") as dst:
                    for block in iter(lambda: src.read(1 << 20), b""):
                        dst.write(block)

    # Read it back: every entry safe and under PPSA98476/, nothing missing, nothing changed
    with zipfile.ZipFile(tmp) as z:
        bad = z.testzip()
        if bad:
            fail(f"{bad} is damaged in the zip")
        names = [i.filename for i in z.infolist()]
        if not all(n == TITLE_ID + "/" or (safe_name(n) and n.startswith(TITLE_ID + "/")) for n in names):
            fail("the zip has an entry the title update would refuse")
        want = {TITLE_ID + "/"} | {name + ("/" if p.is_dir() else "") for p, name in entries}
        if set(names) != want or len(names) != len(want):
            fail("the zip does not hold exactly the title's files")
        for p, name in entries:
            if p.is_file() and hashlib.sha256(z.read(name)).hexdigest() != sha256_of(p):
                fail(f"{name} differs in the zip")
        for info in z.infolist():
            have_mode = stat.S_IMODE(info.external_attr >> 16)
            want_mode = 0o755 if info.is_dir() else zip_mode(info.filename)
            if have_mode != want_mode:
                fail(f"{info.filename} is stored {have_mode:04o}, not {want_mode:04o}")
    size = tmp.stat().st_size
    if size > MAX_ZIP_BYTES:
        fail("the zip is larger than 2 GiB")
    os.replace(tmp, out)
    digest = sha256_of(out)
    Path(str(out) + ".sha256").write_text(f"{digest}  {out.name}\n")
    print(f"package: {out} ({size} bytes, {len(names)} entries, sha256 {digest})")


if __name__ == "__main__":
    main()
