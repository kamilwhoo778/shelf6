/*
 * Debrid Manager - the Mac preview's PNG writer (zlib from the macOS SDK; no third-party code).
 *
 * Copyright (C) 2026 JohninNL
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "preview.hpp"

#include <zlib.h>

#include <cstdio>
#include <vector>

namespace dm::preview {

namespace {

void put32(std::vector<uint8_t> &out, uint32_t value)
{
	for (int shift = 24; shift >= 0; shift -= 8) {
		out.push_back((uint8_t)(value >> shift));
	}
}

void chunk(std::vector<uint8_t> &out, const char type[4], const std::vector<uint8_t> &data)
{
	put32(out, (uint32_t)data.size());
	const size_t start = out.size();
	out.insert(out.end(), type, type + 4);
	out.insert(out.end(), data.begin(), data.end());
	put32(out, (uint32_t)crc32(0, out.data() + start, (uInt)(out.size() - start)));
}

} // namespace

bool write_png(const char *path, const uint8_t *rgb, uint32_t width, uint32_t height)
{
	// Each scanline: filter byte 0, then RGBA with an opaque alpha
	std::vector<uint8_t> raw((size_t)height * (1 + (size_t)width * 4));
	size_t o = 0;
	for (uint32_t y = 0; y < height; y++) {
		raw[o++] = 0;
		const uint8_t *row = rgb + (size_t)y * width * 3;
		for (uint32_t x = 0; x < width; x++) {
			raw[o++] = row[x * 3];
			raw[o++] = row[x * 3 + 1];
			raw[o++] = row[x * 3 + 2];
			raw[o++] = 255;
		}
	}
	uLongf packedSize = compressBound((uLong)raw.size());
	std::vector<uint8_t> packed(packedSize);
	if (compress2(packed.data(), &packedSize, raw.data(), (uLong)raw.size(), 6) != Z_OK) {
		return false;
	}
	packed.resize(packedSize);

	std::vector<uint8_t> png = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	std::vector<uint8_t> header;
	put32(header, width);
	put32(header, height);
	header.insert(header.end(), { 8, 6, 0, 0, 0 }); // 8 bits, RGBA, deflate, no filter scheme, no interlace
	chunk(png, "IHDR", header);
	chunk(png, "IDAT", packed);
	chunk(png, "IEND", {});

	FILE *file = std::fopen(path, "wb");
	if (!file) {
		return false;
	}
	const bool ok = std::fwrite(png.data(), 1, png.size(), file) == png.size();
	return std::fclose(file) == 0 && ok;
}

} // namespace dm::preview
