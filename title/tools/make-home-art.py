#!/usr/bin/env python3
"""Debrid Manager title - the home-screen pictures from the source art in title/art/.

    python3 title/tools/make-home-art.py [--ddsconv-dir ../ddsconv] [--uber 2]

Writes into title/ps5/sce_sys/:
  icon0.png              512x512, from art/home-monolith.png (the app's tile)
  pic0.dds pic1.dds pic2.dds   3840x2160 BC7, from art/home-backdrop.png (the backdrop)

The BC7 encoder is ../ddsconv's png2dds (stb_image + bc7enc), compiled for this machine into
title/build/home-art/ (ddsconv's own build folder may hold a binary for another system). The
3840x2160 PNGs it encodes stay beside it for inspection. Needs Pillow and clang++.

Copyright (C) 2026 JohninNL
SPDX-License-Identifier: GPL-3.0-or-later
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image

TITLE = Path(__file__).resolve().parent.parent
ART = TITLE / "art"
SCE_SYS = TITLE / "ps5" / "sce_sys"
WORK = TITLE / "build" / "home-art"


def cover(image, width, height):
    """Scale to fill width x height, then crop the centre."""
    scale = max(width / image.width, height / image.height)
    resized = image.resize((round(image.width * scale), round(image.height * scale)), Image.LANCZOS)
    left, top = (resized.width - width) // 2, (resized.height - height) // 2
    return resized.crop((left, top, left + width, top + height))


def png2dds(ddsconv):
    binary = WORK / "png2dds"
    sources = [ddsconv / "png2dds.cpp", ddsconv / "bc7enc.cpp"]
    if binary.exists() and all(binary.stat().st_mtime >= s.stat().st_mtime for s in sources):
        return binary
    cxx = shutil.which("clang++") or shutil.which("c++")
    if not cxx:
        sys.exit("make-home-art.py: no C++ compiler (xcode-select --install)")
    subprocess.run([cxx, "-O2", "-std=c++17", "-I", str(ddsconv), "-o", str(binary), *map(str, sources)], check=True)
    return binary


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ddsconv-dir", type=Path, default=TITLE.parent.parent / "ddsconv")
    parser.add_argument("--uber", type=int, default=2, help="bc7enc quality 0 (fast) to 4 (slow)")
    args = parser.parse_args()
    WORK.mkdir(parents=True, exist_ok=True)
    encoder = png2dds(args.ddsconv_dir)

    icon = cover(Image.open(ART / "home-monolith.png").convert("RGB"), 512, 512)
    icon.save(SCE_SYS / "icon0.png", optimize=True)

    backdrop = cover(Image.open(ART / "home-backdrop.png").convert("RGB"), 3840, 2160)
    png = WORK / "backdrop-3840x2160.png"
    backdrop.save(png)
    for name in ("pic0", "pic1", "pic2"):
        subprocess.run([str(encoder), str(png), str(SCE_SYS / f"{name}.dds"), "--uber", str(args.uber)], check=True)
    print(f"home art: {SCE_SYS}/icon0.png, pic0.dds, pic1.dds, pic2.dds")


if __name__ == "__main__":
    main()
