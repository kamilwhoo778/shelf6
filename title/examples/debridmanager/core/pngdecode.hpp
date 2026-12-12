// A small PNG reader for the title's own art (the backdrop): 8-bit grey, grey+alpha, RGB, RGBA or palette
// images, not interlaced. It has its own inflate, so the title needs no image library. Plain C++, no kit or
// Vulkan includes; title/tests/test_png.cpp checks it against the shipped picture.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dm {

struct Image {
	int width = 0;
	int height = 0;
	std::vector<uint8_t> rgba; // width * height * 4, top row first, straight alpha
};

// Inflates a zlib stream (RFC 1950 header, RFC 1951 data, Adler-32 checked). Returns false on any error.
bool zlib_inflate(const uint8_t *data, size_t size, std::vector<uint8_t> &out, size_t max_out = size_t(1) << 31);

// Decodes a PNG file held in memory. On failure returns false and says why in `error` (when given). A picture wider or
// taller than max_dimension is refused from its header, before anything is allocated: the raw pixels of a 16384 x 16384
// picture are 1 GiB, and twice that with the converted copy. (The Install section asks for 4096 for art, 1024 for icons.)
inline constexpr int kMaxPngDimension = 16384;
bool decode_png(const uint8_t *data, size_t size, Image &image, std::string *error = nullptr, int max_dimension = kMaxPngDimension);

// The whole file at `path`; empty when it cannot be read
std::vector<uint8_t> read_file(const std::string &path);

} // namespace dm
