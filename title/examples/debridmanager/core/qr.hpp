// A QR code for a text, as a grid of dark and light modules (Project Nayuki's qrcodegen, vendored in
// title/third_party/qrcodegen). No GPU and no kit: the sign-in card draws the grid, the tests read it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dm {

struct QrCode {
	int size = 0;                        // modules along a side, 0 when the text could not be encoded
	std::vector<uint8_t> modules;        // size * size, row by row: 1 is a dark module
	bool ok() const { return size > 0; }
	bool dark(int x, int y) const {
		return x >= 0 && y >= 0 && x < size && y < size && modules[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] != 0;
	}
};

// Medium error correction (about 15% of the code can be damaged), the smallest version that fits, automatic mask.
// An empty text, or one too long for a version 40 code, gives size 0. The quiet zone (four light modules all round)
// is not part of the grid: kQuietModules is what a drawing must leave.
QrCode make_qr(const std::string &text);
inline constexpr int kQuietModules = 4;

} // namespace dm
