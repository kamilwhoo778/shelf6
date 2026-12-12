#include "pngdecode.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dm {

namespace {

// ---------- inflate ----------

struct Bits {
	const uint8_t *p;
	const uint8_t *end;
	uint32_t buf = 0;
	int count = 0;
	bool overrun = false;

	// n <= 16 bits, least significant first
	uint32_t get(int n) {
		while (count < n) {
			uint32_t byte = 0;
			if (p < end)
				byte = *p++;
			else
				overrun = true;
			buf |= byte << count;
			count += 8;
		}
		uint32_t v = buf & ((1u << n) - 1u);
		buf >>= n;
		count -= n;
		return v;
	}
	void align() {
		buf = 0;
		count = 0;
	}
};

constexpr int kMaxBits = 15;

struct Huffman {
	uint16_t count[kMaxBits + 1];
	uint16_t symbol[288];

	// lengths[i] is the code length of symbol i (0 = unused). Returns false for an over-subscribed code.
	bool build(const uint8_t *lengths, int n) {
		std::memset(count, 0, sizeof count);
		for (int i = 0; i < n; i++)
			count[lengths[i]]++;
		count[0] = 0;
		int left = 1;
		for (int len = 1; len <= kMaxBits; len++) {
			left <<= 1;
			left -= count[len];
			if (left < 0)
				return false;
		}
		uint16_t offsets[kMaxBits + 2];
		offsets[1] = 0;
		for (int len = 1; len <= kMaxBits; len++)
			offsets[len + 1] = static_cast<uint16_t>(offsets[len] + count[len]);
		for (int i = 0; i < n; i++)
			if (lengths[i])
				symbol[offsets[lengths[i]]++] = static_cast<uint16_t>(i);
		return true;
	}

	// The next symbol, or -1 on an invalid code
	int decode(Bits &bits) const {
		int code = 0, first = 0, index = 0;
		for (int len = 1; len <= kMaxBits; len++) {
			code |= static_cast<int>(bits.get(1));
			const int c = count[len];
			if (code - c < first)
				return symbol[index + (code - first)];
			index += c;
			first += c;
			first <<= 1;
			code <<= 1;
		}
		return -1;
	}
};

const uint16_t kLengthBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool inflate_codes(Bits &bits, const Huffman &lit, const Huffman &dist, std::vector<uint8_t> &out, size_t max_out) {
	for (;;) {
		int sym = lit.decode(bits);
		if (sym < 0 || bits.overrun)
			return false;
		if (sym < 256) {
			if (out.size() >= max_out)
				return false;
			out.push_back(static_cast<uint8_t>(sym));
		} else if (sym == 256) {
			return true;
		} else {
			sym -= 257;
			if (sym >= 29)
				return false;
			const size_t len = kLengthBase[sym] + bits.get(kLengthExtra[sym]);
			const int d = dist.decode(bits);
			if (d < 0 || d >= 30)
				return false;
			const size_t back = kDistBase[d] + bits.get(kDistExtra[d]);
			if (back > out.size() || out.size() + len > max_out || bits.overrun)
				return false;
			size_t from = out.size() - back;
			for (size_t i = 0; i < len; i++)
				out.push_back(out[from + i]);
		}
	}
}

bool inflate_raw(Bits &bits, std::vector<uint8_t> &out, size_t max_out) {
	for (;;) {
		const bool last = bits.get(1) != 0;
		const uint32_t type = bits.get(2);
		if (type == 0) {
			bits.align();
			if (bits.end - bits.p < 4)
				return false;
			const uint32_t len = bits.p[0] | (bits.p[1] << 8);
			const uint32_t nlen = bits.p[2] | (bits.p[3] << 8);
			bits.p += 4;
			if ((len ^ 0xffffu) != nlen || static_cast<size_t>(bits.end - bits.p) < len || out.size() + len > max_out)
				return false;
			out.insert(out.end(), bits.p, bits.p + len);
			bits.p += len;
		} else if (type == 1) {
			uint8_t lengths[288];
			int i = 0;
			for (; i < 144; i++) lengths[i] = 8;
			for (; i < 256; i++) lengths[i] = 9;
			for (; i < 280; i++) lengths[i] = 7;
			for (; i < 288; i++) lengths[i] = 8;
			Huffman lit, dist;
			lit.build(lengths, 288);
			uint8_t dl[30];
			std::memset(dl, 5, sizeof dl);
			dist.build(dl, 30);
			if (!inflate_codes(bits, lit, dist, out, max_out))
				return false;
		} else if (type == 2) {
			const int nlen = static_cast<int>(bits.get(5)) + 257;
			const int ndist = static_cast<int>(bits.get(5)) + 1;
			const int ncode = static_cast<int>(bits.get(4)) + 4;
			if (nlen > 286 || ndist > 30)
				return false;
			static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
			uint8_t lengths[320];
			std::memset(lengths, 0, sizeof lengths);
			for (int i = 0; i < ncode; i++)
				lengths[order[i]] = static_cast<uint8_t>(bits.get(3));
			Huffman lencode;
			if (!lencode.build(lengths, 19))
				return false;
			uint8_t table[320];
			std::memset(table, 0, sizeof table);
			int index = 0;
			while (index < nlen + ndist) {
				int sym = lencode.decode(bits);
				if (sym < 0 || bits.overrun)
					return false;
				if (sym < 16) {
					table[index++] = static_cast<uint8_t>(sym);
				} else {
					int len = 0, rep;
					if (sym == 16) {
						if (index == 0)
							return false;
						len = table[index - 1];
						rep = 3 + static_cast<int>(bits.get(2));
					} else if (sym == 17) {
						rep = 3 + static_cast<int>(bits.get(3));
					} else {
						rep = 11 + static_cast<int>(bits.get(7));
					}
					if (index + rep > nlen + ndist)
						return false;
					while (rep--)
						table[index++] = static_cast<uint8_t>(len);
				}
			}
			if (table[256] == 0)
				return false;
			Huffman lit, dist;
			if (!lit.build(table, nlen))
				return false;
			if (!dist.build(table + nlen, ndist))
				return false;
			if (!inflate_codes(bits, lit, dist, out, max_out))
				return false;
		} else {
			return false;
		}
		if (bits.overrun)
			return false;
		if (last)
			return true;
	}
}

uint32_t adler32(const uint8_t *p, size_t n) {
	uint32_t a = 1, b = 0;
	while (n) {
		const size_t chunk = n < 5552 ? n : 5552;
		for (size_t i = 0; i < chunk; i++) {
			a += p[i];
			b += a;
		}
		a %= 65521;
		b %= 65521;
		p += chunk;
		n -= chunk;
	}
	return (b << 16) | a;
}

uint32_t be32(const uint8_t *p) {
	return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool fail(std::string *error, const std::string &text) {
	if (error)
		*error = text;
	return false;
}

int paeth(int a, int b, int c) {
	const int p = a + b - c;
	const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
	if (pa <= pb && pa <= pc)
		return a;
	return pb <= pc ? b : c;
}

} // namespace

bool zlib_inflate(const uint8_t *data, size_t size, std::vector<uint8_t> &out, size_t max_out) {
	out.clear();
	if (size < 6)
		return false;
	// CM must be 8 (deflate), the window at most 32 KiB, no preset dictionary, header check divisible by 31
	if ((data[0] & 0x0f) != 8 || (data[0] >> 4) > 7 || (data[1] & 0x20) || ((data[0] << 8) | data[1]) % 31 != 0)
		return false;
	Bits bits{data + 2, data + size};
	if (!inflate_raw(bits, out, max_out))
		return false;
	// The Adler-32 follows the data on a byte boundary
	if (bits.end - bits.p < 4)
		return false;
	return be32(bits.p) == adler32(out.data(), out.size());
}

bool decode_png(const uint8_t *data, size_t size, Image &image, std::string *error, int max_dimension) {
	static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
	if (size < 8 || std::memcmp(data, signature, 8) != 0)
		return fail(error, "not a PNG file");
	size_t pos = 8;
	int width = 0, height = 0, depth = 0, color = -1, interlace = 0;
	std::vector<uint8_t> palette, alpha_table, idat;
	bool have_header = false, have_end = false;
	while (pos + 12 <= size) {
		const uint32_t length = be32(data + pos);
		const uint8_t *type = data + pos + 4;
		if (length > size - pos - 12)
			return fail(error, "a PNG chunk runs past the end of the file");
		const uint8_t *body = data + pos + 8;
		if (!std::memcmp(type, "IHDR", 4)) {
			if (length != 13)
				return fail(error, "bad PNG header");
			width = static_cast<int>(be32(body));
			height = static_cast<int>(be32(body + 4));
			depth = body[8];
			color = body[9];
			interlace = body[12];
			have_header = true;
		} else if (!std::memcmp(type, "PLTE", 4)) {
			palette.assign(body, body + length);
		} else if (!std::memcmp(type, "tRNS", 4)) {
			alpha_table.assign(body, body + length);
		} else if (!std::memcmp(type, "IDAT", 4)) {
			idat.insert(idat.end(), body, body + length);
		} else if (!std::memcmp(type, "IEND", 4)) {
			have_end = true;
			break;
		}
		pos += 12 + length;
	}
	if (!have_header || !have_end)
		return fail(error, "the PNG is incomplete");
	if (width <= 0 || height <= 0 || width > kMaxPngDimension || height > kMaxPngDimension)
		return fail(error, "the PNG size is not supported");
	if (width > max_dimension || height > max_dimension)
		return fail(error, "the PNG is too large (" + std::to_string(width) + " x " + std::to_string(height) + ")");
	if (depth != 8 || interlace != 0)
		return fail(error, "only 8-bit PNGs that are not interlaced are supported");
	int channels;
	switch (color) {
	case 0: channels = 1; break;
	case 2: channels = 3; break;
	case 3: channels = 1; break;
	case 4: channels = 2; break;
	case 6: channels = 4; break;
	default: return fail(error, "the PNG colour type is not supported");
	}
	if (color == 3 && palette.size() < 3)
		return fail(error, "the PNG has no palette");
	const size_t stride = static_cast<size_t>(width) * channels;
	const size_t expected = (stride + 1) * static_cast<size_t>(height);
	std::vector<uint8_t> raw;
	if (!zlib_inflate(idat.data(), idat.size(), raw, expected) || raw.size() != expected)
		return fail(error, "the PNG pixel data is damaged");

	// Undo the row filters in place
	for (int y = 0; y < height; y++) {
		uint8_t *row = raw.data() + static_cast<size_t>(y) * (stride + 1);
		const uint8_t filter = row[0];
		uint8_t *cur = row + 1;
		const uint8_t *up = y > 0 ? row - stride : nullptr; // the previous row, already unfiltered
		for (size_t i = 0; i < stride; i++) {
			const int a = i >= static_cast<size_t>(channels) ? cur[i - channels] : 0;
			const int b = up ? up[i] : 0;
			const int c = (up && i >= static_cast<size_t>(channels)) ? up[i - channels] : 0;
			int add;
			switch (filter) {
			case 0: add = 0; break;
			case 1: add = a; break;
			case 2: add = b; break;
			case 3: add = (a + b) / 2; break;
			case 4: add = paeth(a, b, c); break;
			default: return fail(error, "the PNG uses an unknown row filter");
			}
			cur[i] = static_cast<uint8_t>(cur[i] + add);
		}
	}

	image.width = width;
	image.height = height;
	image.rgba.assign(static_cast<size_t>(width) * height * 4, 255);
	for (int y = 0; y < height; y++) {
		const uint8_t *src = raw.data() + static_cast<size_t>(y) * (stride + 1) + 1;
		uint8_t *dst = image.rgba.data() + static_cast<size_t>(y) * width * 4;
		for (int x = 0; x < width; x++, dst += 4) {
			switch (color) {
			case 0: dst[0] = dst[1] = dst[2] = src[x]; break;
			case 2: dst[0] = src[x * 3]; dst[1] = src[x * 3 + 1]; dst[2] = src[x * 3 + 2]; break;
			case 3: {
				const size_t i = src[x];
				if (i * 3 + 2 < palette.size()) {
					dst[0] = palette[i * 3];
					dst[1] = palette[i * 3 + 1];
					dst[2] = palette[i * 3 + 2];
				}
				if (i < alpha_table.size())
					dst[3] = alpha_table[i];
				break;
			}
			case 4: dst[0] = dst[1] = dst[2] = src[x * 2]; dst[3] = src[x * 2 + 1]; break;
			case 6: std::memcpy(dst, src + x * 4, 4); break;
			}
		}
	}
	return true;
}

std::vector<uint8_t> read_file(const std::string &path) {
	std::vector<uint8_t> data;
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f)
		return data;
	uint8_t buf[65536];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof buf, f)) > 0)
		data.insert(data.end(), buf, buf + n);
	std::fclose(f);
	return data;
}

} // namespace dm
