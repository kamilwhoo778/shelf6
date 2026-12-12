// The pairs of colours the title's text rests on, measured the way the screens draw them (core/contrast.hpp is the one source of the
// numbers; kit/theme.cpp and the chip fill use it).
#include "check.hpp"
#include "contrast.hpp"

#include <cstdio>

using namespace dm;

static std::uint32_t scaled(std::uint32_t rgb, double k) {
	auto ch = [&](int shift) { return static_cast<std::uint32_t>(((rgb >> shift) & 255) * k + 0.5) & 255u; };
	return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

TEST(the_contrast_arithmetic_is_the_standard_one) {
	CHECK(std::abs(contrast_ratio(0xffffff, 0x000000) - 21.0) < 0.001);
	CHECK(std::abs(contrast_ratio(0x777777, 0xffffff) - 4.48) < 0.01);   // the well-known grey that just misses 4.5
	CHECK(std::abs(contrast_ratio(0x767676, 0xffffff) - 4.54) < 0.01);   // ... and the one that just passes
	CHECK(std::abs(contrast_ratio(0x123456, 0x654321) - contrast_ratio(0x654321, 0x123456)) < 1e-9);
}

TEST(a_secondary_button_label_reads_on_its_fill) {
	// the label is the page's warm white; it measured 4.35:1 on the old fill (#657180)
	CHECK(contrast_ratio(kRgbText, 0x657180) < 4.5);
	CHECK(contrast_ratio(kRgbText, kRgbControlFill) >= 4.5);
	std::printf("  secondary button: %.2f:1\n", contrast_ratio(kRgbText, kRgbControlFill));
}

TEST(a_chip_reads_on_the_brightest_surface_it_sits_on_and_on_the_usual_ones) {
	const std::uint32_t inks[] = {kRgbAccent, kRgbMuted, kRgbSuccess, kRgbDanger};
	const std::uint32_t surfaces[] = {kRgbPage, kRgbCard, kRgbRaised, kRgbBrightestChipSurface};
	double worst = 99.0;
	for (std::uint32_t ink : inks)
		for (std::uint32_t surface : surfaces)
			for (double dim : {1.0, 0.9}) {   // a card that is not focused draws its ink a little dimmer
				const std::uint32_t text = scaled(ink, dim);
				const double c = contrast_ratio(text, chip_fill_rgb(surface, text));
				worst = std::min(worst, c);
				CHECK(c >= 4.5);
			}
	std::printf("  chips: worst %.2f:1\n", worst);
	// the old fill (the ink at 16% straight on the surface) did not hold on a lit surface
	const std::uint32_t old_fill = blend_rgb(kRgbBrightestChipSurface, kRgbAccent, 0.16);
	CHECK(contrast_ratio(kRgbAccent, old_fill) < 4.5);
}

TEST(the_rest_of_the_text_pairs_hold) {
	for (std::uint32_t surface : {kRgbPage, kRgbCard, kRgbRaised}) {
		CHECK(contrast_ratio(kRgbText, surface) >= 4.5);
		CHECK(contrast_ratio(kRgbMuted, surface) >= 4.5);
		CHECK(contrast_ratio(kRgbAccent, surface) >= 4.5);
	}
	CHECK(contrast_ratio(kRgbAccentText, kRgbAccent) >= 4.5);   // the primary button's label
}

TEST_MAIN()
