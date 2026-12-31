"""A built title folder and its package, for the host tests (make_title_zip.py, test_package_title.py).

make_dist writes what title/tools/build-mac.sh leaves in title/dist/PPSA98476, in small files with the same layout and
the modes the build leaves (eboot.bin and the modules without an execute bit); package packs it with tools/package_title.py, the tool ./build.sh title uses.
"""
import json
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PACKAGER = os.path.join(HERE, "..", "tools", "package_title.py")
ELF = b"\x7fELF" + b"service " * 600
HELPER = b"\x7fELF" + b"installer " * 100


def music():
    """The home screen's music as the PS5 takes it: 48 kHz ATRAC9 in stereo, one loop over all of it."""
    guid = bytes.fromhex("d242e147ba368d4d88fc61654f8c836c")
    fmt = struct.pack("<HHIIHHHHI", 0xFFFE, 2, 48000, 21000, 448, 0, 34, 1024, 3) + guid + bytes(12)
    loop = bytes(28) + struct.pack("<II", 1, 0) + struct.pack("<6I", 0, 0, 256, 1279, 0, 0)
    body = b"".join(name + struct.pack("<I", len(data)) + data for name, data in
                    ((b"fmt ", fmt), (b"fact", struct.pack("<III", 1024, 256, 256)), (b"smpl", loop), (b"data", bytes(896))))
    return b"RIFF" + struct.pack("<I", 4 + len(body)) + b"WAVE" + body


def make_dist(folder, content_version="09.009.009"):
    """The title folder at folder/PPSA98476; returns its path."""
    root = os.path.join(folder, "PPSA98476")
    param = {"titleId": "PPSA98476", "contentVersion": content_version,
             "localizedParameters": {"en-US": {"titleName": "Debrid Manager"}}}
    files = {
        "eboot.bin": (b"\x7fELF" + b"title " * 300, 0o644),
        "LEGAL.txt": (b"licences\n", 0o644),
        "sce_sys/param.json": (json.dumps(param).encode(), 0o644),
        "sce_sys/icon0.png": (b"\x89PNG" + bytes(range(256)), 0o644),
        "sce_sys/snd0.at9": (music(), 0o644),
        "sce_module/libvk.prx": (b"\x7fELF" + b"prx " * 100, 0o644),
        "sce_module/libc.PRX": (b"\x7fELF" + b"prx " * 100, 0o600),
        "sce_module/libm.sprx": (b"\x7fELF" + b"sprx " * 100, 0o644),
        "tools/helper.self": (b"\x7fELF" + b"self " * 100, 0o644),
        "sce_module/libfoo.prx.esbak": (b"backup\n", 0o755),
        "assets/script.sh": (b"#!/bin/sh\n", 0o755),
        "shaders/a.spv": (bytes(range(256)) * 40, 0o644),
        "assets/debrid-manager.elf": (ELF, 0o644),
        "assets/pkg-installer.elf": (HELPER, 0o644),
        "assets/dm/release-notes.txt": (b"Debrid Manager 9.9.9\n\n- notes\n", 0o644),
        "assets/hui/fonts/x.huifont": (b"font" * 100, 0o644),
        "assets/NOTICES.txt": (b"notices\n", 0o644),
        "licenses/GPL-3.0.txt": (b"GPL\n", 0o644),
    }
    for rel, (data, mode) in files.items():
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        os.chmod(path, mode)
    return root


def display(content_version):
    """02.000.000 -> 2.0.0"""
    return ".".join(str(int(p)) for p in content_version.split("."))


def package(root, out, version, check=True):
    """Runs the packager; returns the finished process."""
    return subprocess.run([sys.executable, "-I", PACKAGER, root, out, "--version", version],
                          check=check, capture_output=True, text=True)
