"""A built title folder and its package, for the host tests (make_title_zip.py, test_package_title.py).

make_dist writes what title/tools/build-mac.sh leaves in title/dist/PPSA83626, in small files with the same layout and
the modes the build leaves (eboot.bin and the modules without an execute bit); package packs it with tools/package_title.py, the tool ./build.sh title uses.
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PACKAGER = os.path.join(HERE, "..", "tools", "package_title.py")
ELF = b"\x7fELF" + b"service " * 600
HELPER = b"\x7fELF" + b"installer " * 100


def make_dist(folder, content_version="09.009.009"):
    """The title folder at folder/PPSA83626; returns its path."""
    root = os.path.join(folder, "PPSA83626")
    param = {"titleId": "PPSA83626", "contentVersion": content_version,
             "localizedParameters": {"en-US": {"titleName": "Debrid Manager"}}}
    files = {
        "eboot.bin": (b"\x7fELF" + b"title " * 300, 0o644),
        "LEGAL.txt": (b"licences\n", 0o644),
        "sce_sys/param.json": (json.dumps(param).encode(), 0o644),
        "sce_sys/icon0.png": (b"\x89PNG" + bytes(range(256)), 0o644),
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
