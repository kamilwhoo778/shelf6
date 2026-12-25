#!/usr/bin/env python3
"""Makes title/ps5/sce_sys/snd0.at9: the music the PS5 plays on its home screen while Debrid Manager is selected.

    c++ -std=c++17 -O2 -pthread -I. -Isrc/lib/at9 <here>/at9-loop.cpp src/lib/at9/at9_*.cpp -o at9-loop    # in a checkout of
                                                                      # https://gitlab.com/johninnld/ps5-at9-toolkit
    python3 title/tools/make-home-music.py <at9-loop> [--song first-light] [--wav listen.wav]

Needs numpy and ffmpeg. It takes a stretch of one of the app's own songs that comes back to where it began: the start and the
length whose two ends sound most alike, moved until their waves line up, with the end faded into what came before the start. So
the loop has no gap and no jump. The PS5 takes at most 2,097,152 bytes; at 168 kb/s that is just under 100 seconds. The
loudness is the one param.json names (pubtools.loudnessSnd0).

Copyright (C) 2026 JohninNL
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

import numpy as np

TITLE = Path(__file__).resolve().parent.parent
MUSIC = TITLE / "dist/PPSA83626/assets/hui/audio/music"
RATE, KBPS = 48000, 168
SHORTEST, LONGEST = 70.0, 99.0  # seconds
FADE = 3.0                      # seconds of the end that blend into what came before the start
HOP = 2400                      # the ends are compared every 50 ms


def song(path):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-ar", str(RATE), "-ac", "2", "-f", "f32le", "-"],
                         check=True, capture_output=True).stdout
    return np.frombuffer(raw, "<f4").reshape(-1, 2).astype(np.float64)


def sound_of(x):
    """What is heard at each moment: the level in 48 bands, a semitone and a half wide, every HOP samples."""
    mono, size = x.mean(axis=1), 8192
    count = (len(mono) - size) // HOP
    edges = np.unique((55.0 * 2 ** (np.arange(49) / 8) * size / RATE).astype(int))
    window, out = np.hanning(size), np.empty((count, len(edges) - 1))
    for i in range(count):
        power = np.abs(np.fft.rfft(mono[i * HOP:i * HOP + size] * window)) ** 2
        out[i] = np.add.reduceat(power, edges)[:-1]
    return np.log10(out + 1e-6)


def best_loop(x):
    """(start, length) in samples: the two places, SHORTEST to LONGEST apart, that sound most alike for FADE seconds and after."""
    s, span = sound_of(x), int(2 * FADE * RATE / HOP)
    first, last = int((FADE + 1) * RATE / HOP), len(s) - span - 1
    best = (np.inf, 0, 0)
    for lag in range(int(SHORTEST * RATE / HOP), int(LONGEST * RATE / HOP)):
        if first + lag >= last:
            break
        apart = ((s[lag:] - s[:-lag]) ** 2).mean(axis=1)
        total = np.convolve(apart, np.ones(span) / span, "valid")[first:last - lag]
        if len(total) and total.min() < best[0]:
            best = (total.min(), first + int(total.argmin()), lag)
    apart, start, lag = best[0], best[1] * HOP, best[2] * HOP
    # line up the waves: the shift, at most 50 ms, where the two ends go together best
    n = int(FADE * RATE)
    a, b = x[start - n:start].mean(axis=1), x[start + lag - n - HOP:start + lag + HOP].mean(axis=1)
    size = 1 << int(np.ceil(np.log2(len(a) + len(b))))
    match = np.fft.irfft(np.fft.rfft(b, size) * np.conj(np.fft.rfft(a, size)), size)[:2 * HOP + 1]
    lag += int(match.argmax()) - HOP
    alike = np.corrcoef(x[start - n:start].mean(axis=1), x[start + lag - n:start + lag].mean(axis=1))[0, 1]
    return start, lag, apart, alike


def loop_of(x, start, length, alike):
    n = int(FADE * RATE)
    out = x[start:start + length].copy()
    t = (np.arange(n) + 0.5)[:, None] / n
    rise, fall = np.sin(t * np.pi / 2) ** 2, np.cos(t * np.pi / 2) ** 2
    # as loud in the middle of the blend as at its ends, however much the two have in common
    level = np.sqrt(rise ** 2 + fall ** 2 + 2 * max(alike, 0.0) * rise * fall)
    out[-n:] = (out[-n:] * fall + x[start - n:start] * rise) / level
    return out


def loudness(path):
    text = subprocess.run(["ffmpeg", "-nostats", "-i", str(path), "-af", "ebur128=peak=true", "-f", "null", "-"],
                          check=True, capture_output=True, text=True).stderr.split("Summary:")[1]
    values = [line.split() for line in text.splitlines()]
    return float(next(v[1] for v in values if v[:1] == ["I:"])), float(next(v[1] for v in values if v[:1] == ["Peak:"]))


def write(path, x):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2), w.setsampwidth(2), w.setframerate(RATE)
        w.writeframes((np.clip(x, -1, 1) * 32767).round().astype("<i2").tobytes())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("encoder")
    ap.add_argument("--song", default="first-light")
    ap.add_argument("--wav", help="also write the loop, twice in a row, to listen to its seam")
    ap.add_argument("--out", default=str(TITLE / "ps5/sce_sys/snd0.at9"))
    args = ap.parse_args()
    want = float(json.loads((TITLE / "ps5/sce_sys/param.json").read_text())["pubtools"]["loudnessSnd0"])
    x = song(MUSIC / f"{args.song}.ogg")
    start, length, apart, alike = best_loop(x)
    loop = loop_of(x, start, length, alike)
    with tempfile.TemporaryDirectory() as folder:
        wav = Path(folder) / "loop.wav"
        write(wav, loop)
        loop *= 10 ** ((want - loudness(wav)[0]) / 20)
        write(wav, loop)
        lufs, peak = loudness(wav)
        subprocess.run([args.encoder, str(wav), args.out, str(KBPS)], check=True)
    if args.wav:
        write(args.wav, np.concatenate([loop, loop]))
    print(f"{args.song}: {length / RATE:.2f} s from {start / RATE:.2f} s; ends differ {apart:.3f}, waves alike {alike:.2f}; "
          f"{lufs:.1f} LUFS, peak {peak:.1f} dBFS; {Path(args.out).stat().st_size} bytes")
    if Path(args.out).stat().st_size > 2 << 20:
        sys.exit("make-home-music.py: more than the PS5 takes")


if __name__ == "__main__":
    main()
