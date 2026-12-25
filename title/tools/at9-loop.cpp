// The encoder of title/tools/make-home-music.py, on the library of https://gitlab.com/johninnld/ps5-at9-toolkit (from Ghostlight).
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
// A seamless loop: the encoder hears the music go round before the start and after the end, so neither edge is coded against silence.
#include "src/lib/at9/at9.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
int main(int c, char **v) {
    if (c != 4) { std::fprintf(stderr, "loop_cli in.wav out.at9 kbps\n"); return 2; }
    std::ifstream f(v[1], std::ios::binary);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), {});
    at9::Audio a; std::string e;
    if (!at9::decode_file(b, a, e) || a.rate != 48000 || a.channels != 2) { std::fprintf(stderr, "48 kHz stereo wanted %s\n", e.c_str()); return 2; }
    const int kbps = std::atoi(v[3]);
    const size_t n = a.pcm.size() / 2, sf = 1024, lead = 8 * sf;
    std::vector<double> l, r;
    for (size_t i = 0; i < n + 2 * lead; i++) { const size_t k = (i + n - lead) % n; l.push_back(a.pcm[2 * k]); r.push_back(a.pcm[2 * k + 1]); }
    const auto all = at9::detail::encode_atrac9(l, r, kbps, 0);
    const size_t bytes = kbps * 1000 * sf / 48000 / 8, keep = (n + 256 + sf - 1) / sf;
    const std::vector<uint8_t> data(all.begin() + 8 * bytes, all.begin() + (8 + keep) * bytes);
    const auto out = at9::detail::build_at9(kbps, (uint32_t)n, data, true);
    std::ofstream(v[2], std::ios::binary).write((const char *)out.data(), (std::streamsize)out.size());
    std::printf("%zu frames, %zu superframes of %zu bytes, %zu bytes\n", n, keep, bytes, out.size());
}
