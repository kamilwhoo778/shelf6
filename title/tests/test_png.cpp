// The PNG reader and its inflate: synthetic pictures of every supported colour type (made by PIL, which picks
// the row filters), damaged input, and the shipped backdrop checked against PIL's own decode.
#include "check.hpp"
#include "pngdecode.hpp"

#include <cstdlib>

using namespace dm;

static std::string fixture(const char *name) {
	const char *dir = std::getenv("DM_FIXTURES");
	return std::string(dir ? dir : "fixtures") + "/" + name;
}

static void rgb_of(int x, int y, uint8_t out[3]) {
	out[0] = static_cast<uint8_t>((x * 7 + y * 3) & 255);
	out[1] = static_cast<uint8_t>((x * y) & 255);
	out[2] = static_cast<uint8_t>(((x * 13) ^ (y * 5)) & 255);
}

static Image load(const char *name, bool &ok, std::string *error = nullptr) {
	Image image;
	std::vector<uint8_t> data = read_file(fixture(name));
	ok = !data.empty() && decode_png(data.data(), data.size(), image, error);
	return image;
}

TEST(png_rgb) {
	bool ok;
	Image im = load("pattern-rgb.png", ok);
	CHECK(ok);
	CHECK_EQ(im.width, 97);
	CHECK_EQ(im.height, 61);
	bool same = ok && im.rgba.size() == 97u * 61 * 4;
	for (int y = 0; same && y < 61; y++)
		for (int x = 0; x < 97; x++) {
			uint8_t e[3];
			rgb_of(x, y, e);
			const uint8_t *p = &im.rgba[(static_cast<size_t>(y) * 97 + x) * 4];
			if (p[0] != e[0] || p[1] != e[1] || p[2] != e[2] || p[3] != 255) {
				same = false;
				break;
			}
		}
	CHECK(same);
}

TEST(png_rgba) {
	bool ok;
	Image im = load("pattern-rgba.png", ok);
	CHECK(ok);
	bool same = ok;
	for (int y = 0; same && y < 61; y++)
		for (int x = 0; x < 97; x++) {
			uint8_t e[3];
			rgb_of(x, y, e);
			const uint8_t *p = &im.rgba[(static_cast<size_t>(y) * 97 + x) * 4];
			if (p[0] != e[0] || p[1] != e[1] || p[2] != e[2] || p[3] != ((x * 2 + y) & 255)) {
				same = false;
				break;
			}
		}
	CHECK(same);
}

TEST(png_gray_and_palette) {
	bool ok;
	Image g = load("pattern-gray.png", ok);
	CHECK(ok);
	bool same = ok;
	for (int y = 0; same && y < 61; y++)
		for (int x = 0; x < 97; x++) {
			const uint8_t *p = &g.rgba[(static_cast<size_t>(y) * 97 + x) * 4];
			const int v = (x * 3 + y * 5) & 255;
			if (p[0] != v || p[1] != v || p[2] != v || p[3] != 255) {
				same = false;
				break;
			}
		}
	CHECK(same);

	Image pal = load("pattern-palette.png", ok);
	CHECK(ok);
	same = ok;
	for (int y = 0; same && y < 61; y++)
		for (int x = 0; x < 97; x++) {
			const uint8_t *p = &pal.rgba[(static_cast<size_t>(y) * 97 + x) * 4];
			const int i = (x / 3 + y / 2) % 16;
			const int alpha = i == 0 ? 255 : i == 1 ? 0 : i == 2 ? 128 : 255;
			if (p[0] != i * 16 || p[1] != 255 - i * 16 || p[2] != ((i * 37) & 255) || p[3] != alpha) {
				same = false;
				break;
			}
		}
	CHECK(same);
}

TEST(png_refuses_what_it_cannot_read) {
	Image im;
	std::string err;
	CHECK(!decode_png(nullptr, 0, im, &err));
	const uint8_t junk[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
	CHECK(!decode_png(junk, sizeof junk, im, &err));
	CHECK(!err.empty());

	std::vector<uint8_t> data = read_file(fixture("pattern-rgb.png"));
	CHECK(!data.empty());
	// every prefix of a good file fails cleanly (no crash, no success)
	bool any = false;
	for (size_t n = 0; n < data.size(); n += 37)
		if (decode_png(data.data(), n, im, nullptr))
			any = true;
	CHECK(!any);
	// flipped bytes inside the pixel data are caught by the Adler-32 or the inflate (or decode to other pixels, never crash)
	for (size_t i = 60; i < data.size() - 20; i += 53) {
		std::vector<uint8_t> bad = data;
		bad[i] ^= 0x55;
		decode_png(bad.data(), bad.size(), im, nullptr);
	}
	CHECK(true);
	// an interlaced header is refused with a reason
	std::vector<uint8_t> inter = data;
	inter[8 + 8 + 12] = 1; // IHDR's interlace byte
	CHECK(!decode_png(inter.data(), inter.size(), im, &err));
	CHECK(err.find("interlaced") != std::string::npos);
}

// A PNG with only a header and an end: enough to be read until the size check
static std::vector<uint8_t> header_only_png(uint32_t width, uint32_t height) {
	std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
	auto be32 = [&](uint32_t v) {
		for (int shift = 24; shift >= 0; shift -= 8)
			png.push_back(static_cast<uint8_t>(v >> shift));
	};
	be32(13);
	for (char c : std::string("IHDR"))
		png.push_back(static_cast<uint8_t>(c));
	be32(width);
	be32(height);
	for (uint8_t b : {8, 6, 0, 0, 0})
		png.push_back(b);
	be32(0);   // the checksum is not read
	be32(0);
	for (char c : std::string("IEND"))
		png.push_back(static_cast<uint8_t>(c));
	be32(0);
	return png;
}

TEST(png_refuses_a_picture_above_the_limit_before_it_allocates_anything) {
	Image im;
	std::string err;
	// 16384 x 16384 is the most the decoder knows; art is limited to 4096 and icons to 1024 by the Install section
	std::vector<uint8_t> big = header_only_png(8000, 8000);
	CHECK(!decode_png(big.data(), big.size(), im, &err, 4096));
	CHECK(err.find("too large") != std::string::npos);
	CHECK(im.rgba.empty());
	std::vector<uint8_t> wide = header_only_png(4097, 10);
	CHECK(!decode_png(wide.data(), wide.size(), im, &err, 4096));
	CHECK(err.find("too large") != std::string::npos);
	std::vector<uint8_t> icon = header_only_png(1025, 1025);
	CHECK(!decode_png(icon.data(), icon.size(), im, &err, 1024));
	CHECK(err.find("too large") != std::string::npos);
	// within the limit it goes on to the pixel data (which this file does not have)
	std::vector<uint8_t> ok_size = header_only_png(4096, 4096);
	CHECK(!decode_png(ok_size.data(), ok_size.size(), im, &err, 4096));
	CHECK(err.find("too large") == std::string::npos);
	// the default is what it always was: up to 16384, and 16385 is not supported
	std::vector<uint8_t> huge = header_only_png(16385, 10);
	CHECK(!decode_png(huge.data(), huge.size(), im, &err));
	CHECK(err.find("not supported") != std::string::npos);
	// the real pictures still decode with the limits the cache uses
	std::vector<uint8_t> data = read_file(fixture("pattern-rgb.png"));
	CHECK(decode_png(data.data(), data.size(), im, &err, 1024));
}

TEST(inflate_blocks) {
	std::vector<uint8_t> out;
	// stored
	std::vector<uint8_t> z = read_file(fixture("stored.zlib"));
	CHECK(zlib_inflate(z.data(), z.size(), out));
	CHECK_EQ(out.size(), size_t(3000));
	bool same = true;
	for (int i = 0; i < 3000; i++)
		if (out[i] != ((i * i) & 255))
			same = false;
	CHECK(same);
	// fixed Huffman with back references
	z = read_file(fixture("fixed.zlib"));
	CHECK(zlib_inflate(z.data(), z.size(), out));
	CHECK_EQ(std::string(out.begin(), out.end()), std::string("abcabcabcabc hello hello hello"));
	// dynamic Huffman
	z = read_file(fixture("dynamic.zlib"));
	CHECK(zlib_inflate(z.data(), z.size(), out));
	CHECK_EQ(out.size(), size_t(9000));
	same = true;
	for (int i = 0; i < 9000; i++)
		if (out[i] != (((i % 3000) * (i % 3000)) & 255))
			same = false;
	CHECK(same);
	// a wrong checksum, a cut stream and an output limit
	std::vector<uint8_t> bad = z;
	bad.back() ^= 1;
	CHECK(!zlib_inflate(bad.data(), bad.size(), out));
	CHECK(!zlib_inflate(z.data(), z.size() / 2, out));
	CHECK(!zlib_inflate(z.data(), z.size(), out, 100));
}

TEST(png_backdrop_matches_pil) {
	const char *art = std::getenv("DM_ART");
	std::vector<uint8_t> data = read_file(std::string(art ? art : "art") + "/app-backdrop.png");
	CHECK(!data.empty());
	Image im;
	std::string err;
	CHECK(decode_png(data.data(), data.size(), im, &err));
	CHECK_EQ(im.width, 1920);
	CHECK_EQ(im.height, 1080);
	uint64_t sum = 0;
	for (uint8_t b : im.rgba)
		sum += b;
	// the sum of every byte and some pixels, from PIL's decode of the same file
	CHECK_EQ(sum, uint64_t(841405969));
	auto px = [&](int x, int y, int c) { return int(im.rgba[(static_cast<size_t>(y) * 1920 + x) * 4 + c]); };
	CHECK(px(0, 0, 0) == 26 && px(0, 0, 1) == 23 && px(0, 0, 2) == 24);
	CHECK(px(1919, 1079, 0) == 26 && px(1919, 1079, 1) == 28 && px(1919, 1079, 2) == 33);
	CHECK(px(960, 540, 0) == 100 && px(960, 540, 1) == 82 && px(960, 540, 2) == 75);
	CHECK(px(300, 700, 0) == 191 && px(300, 700, 1) == 119 && px(300, 700, 2) == 55);
	CHECK(px(1500, 450, 0) == 254 && px(1500, 450, 1) == 220 && px(1500, 450, 2) == 134);
}

TEST_MAIN()
