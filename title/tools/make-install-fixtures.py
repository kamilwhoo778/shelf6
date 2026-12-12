#!/usr/bin/env python3
"""Debrid Manager title - the invented pictures of the Install section's preview scenes.

    python3 title/tools/make-install-fixtures.py

Writes into title/tests/fixtures/: icon-<name>.png (256x256) and art-<name>-pic1.png / art-<name>-pic0.png (960x540) for the
invented games in installs-*.json. Everything is drawn from shapes and gradients here: no real game's art, name or logo.
The fixture service (core/fixture_service.hpp) serves them for GET installs/icon and GET installs/art, by the last part of
the item's path.

Copyright (C) 2026 JohninNL
SPDX-License-Identifier: GPL-3.0-or-later
"""
import math
import random
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

OUT = Path(__file__).resolve().parent.parent / "tests" / "fixtures"


def lerp(a, b, t):
    return tuple(round(a[i] + (b[i] - a[i]) * t) for i in range(3))


def gradient(w, h, top, bottom):
    img = Image.new("RGB", (w, h))
    px = img.load()
    for y in range(h):
        c = lerp(top, bottom, y / (h - 1))
        for x in range(w):
            px[x, y] = c
    return img


def icon(name, top, bottom, accent, shape):
    size = 256
    img = gradient(size, size, top, bottom)
    d = ImageDraw.Draw(img, "RGBA")
    cx, cy = size / 2, size / 2
    if shape == "rings":
        for i in range(5):
            r = 100 - i * 18
            d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=accent + (255 - i * 40,), width=7)
    elif shape == "peak":
        d.polygon([(30, 210), (110, 70), (160, 150), (190, 110), (230, 210)], fill=accent + (235,))
        d.ellipse((150, 40, 200, 90), fill=(255, 255, 255, 200))
    elif shape == "waves":
        for k in range(4):
            pts = [(x, 130 + k * 28 + 14 * math.sin(x / 22 + k)) for x in range(0, size + 1, 8)]
            pts += [(size, size), (0, size)]
            d.polygon(pts, fill=accent + (70 + k * 40,))
    elif shape == "diamond":
        d.polygon([(cx, 40), (216, cy), (cx, 216), (40, cy)], fill=accent + (240,))
        d.polygon([(cx, 80), (176, cy), (cx, 176), (80, cy)], fill=top + (255,))
    elif shape == "grid":
        for i in range(1, 6):
            d.line((i * 42, 24, i * 42, 232), fill=accent + (150,), width=4)
            d.line((24, i * 42, 232, i * 42), fill=accent + (150,), width=4)
        d.ellipse((cx - 38, cy - 38, cx + 38, cy + 38), fill=accent + (255,))
    elif shape == "bars":
        for i in range(6):
            h = 50 + (i * 37) % 120
            d.rectangle((26 + i * 34, 226 - h, 26 + i * 34 + 24, 226), fill=accent + (230,))
    elif shape == "star":
        pts = []
        for i in range(10):
            r = 100 if i % 2 == 0 else 42
            a = -math.pi / 2 + i * math.pi / 5
            pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
        d.polygon(pts, fill=accent + (245,))
    img.save(OUT / f"icon-{name}.png", optimize=True)


def art(name, kind, sky_top, sky_bottom, sun, ridge):
    w, h = 960, 540
    img = gradient(w, h, sky_top, sky_bottom)
    d = ImageDraw.Draw(img, "RGBA")
    rnd = random.Random(name + kind)
    sx, sy = w * (0.62 if kind == "pic1" else 0.3), h * 0.42
    for r, a in ((190, 30), (120, 60), (70, 255)):
        d.ellipse((sx - r, sy - r, sx + r, sy + r), fill=sun + (a,))
    for layer in range(4):
        base = h * (0.55 + layer * 0.1)
        amp = 55 - layer * 9
        ph = rnd.random() * 6
        pts = [(x, base - amp * (0.6 + 0.4 * math.sin(x / (90 - layer * 12) + ph)) - amp * 0.3 * math.sin(x / 31 + ph * 2)) for x in range(0, w + 1, 6)]
        pts += [(w, h), (0, h)]
        d.polygon(pts, fill=lerp(ridge, (8, 10, 14), layer / 3) + (255,))
    img = img.filter(ImageFilter.GaussianBlur(0.6))
    img.save(OUT / f"art-{name}-{kind}.png", optimize=True)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    # name = the last part of the item's path in installs-*.json
    icon("Lantern.Keeper.pkg", (34, 28, 60), (12, 16, 38), (240, 190, 110), "rings")
    icon("Lantern.Keeper.Update.pkg", (34, 28, 60), (12, 16, 38), (150, 200, 240), "rings")
    icon("Lantern.Keeper.Frost.Pack.pkg", (24, 44, 70), (10, 24, 46), (170, 220, 245), "star")
    icon("Tidal.Vault", (16, 60, 84), (8, 24, 44), (120, 220, 210), "waves")
    icon("Ember.Frontier.pkg", (84, 36, 22), (36, 16, 14), (245, 160, 80), "peak")
    icon("Hollow.Crown.pkg", (52, 40, 72), (22, 18, 36), (200, 160, 235), "diamond")
    icon("Nightfall.Loop.pkg", (14, 22, 48), (6, 8, 20), (110, 150, 245), "grid")
    icon("Neon.District", (60, 18, 62), (18, 8, 34), (245, 110, 200), "bars")
    icon("Copper.Skyline.2.pkg", (70, 46, 28), (30, 20, 16), (230, 150, 100), "bars")
    art("Tidal.Vault", "pic1", (20, 70, 96), (214, 150, 110), (255, 226, 160), (22, 56, 72))
    art("Tidal.Vault", "pic0", (20, 70, 96), (214, 150, 110), (255, 226, 160), (22, 56, 72))
    art("Neon.District", "pic0", (40, 14, 70), (230, 90, 150), (255, 190, 220), (40, 18, 66))


if __name__ == "__main__":
    main()
