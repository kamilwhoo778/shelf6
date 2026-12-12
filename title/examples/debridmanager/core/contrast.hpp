// The colours the title's readability rests on, with the arithmetic to check them (WCAG 2.x relative luminance and contrast ratio).
// kit/theme.cpp builds its tokens from these constants, and the chip and button fills below are the ones the screens draw, so
// title/tests/test_contrast.cpp checks what is on the screen, not a copy of it.
//
// Text colours stay as the design has them; where a pair fell short the fill under the text was changed (a secondary button, a chip).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dm {

inline constexpr std::uint32_t kRgbPage = 0x101215;
inline constexpr std::uint32_t kRgbCard = 0x191d23;
inline constexpr std::uint32_t kRgbRaised = 0x22272e;
inline constexpr std::uint32_t kRgbText = 0xf1f0eb;
inline constexpr std::uint32_t kRgbMuted = 0xa9b0ba;
inline constexpr std::uint32_t kRgbLine = 0x343b45;
inline constexpr std::uint32_t kRgbControl = 0x657180;      // lines and chevrons (never under text)
inline constexpr std::uint32_t kRgbControlFill = 0x5c6876;  // the fill of a secondary button: its label (kRgbText) reads at 5:1
inline constexpr std::uint32_t kRgbAccent = 0xe8b86d;
inline constexpr std::uint32_t kRgbAccentText = 0x17130d;
inline constexpr std::uint32_t kRgbDanger = 0xf0a29b;
inline constexpr std::uint32_t kRgbSuccess = 0x97c9ac;

// A chip (the state of a download or an install, a kind, a drive) is the page's near-black under its ink at a low alpha, then the
// ink's own tint: the fill is dark whatever lies under it (a card the amber light has warmed, a panel over bright art).
inline constexpr double kChipUnderlayAlpha = 0.85;
inline constexpr double kChipTintAlpha = 0.10;
// The brightest surface a chip is ever drawn on: raised graphite lifted by the light's rim, its glow and a lit panel
inline constexpr std::uint32_t kRgbBrightestChipSurface = 0x96825a;

inline double srgb_to_linear(double c) { return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

inline double relative_luminance(std::uint32_t rgb) {
	const double r = static_cast<double>((rgb >> 16) & 255) / 255.0, g = static_cast<double>((rgb >> 8) & 255) / 255.0, b = static_cast<double>(rgb & 255) / 255.0;
	return 0.2126 * srgb_to_linear(r) + 0.7152 * srgb_to_linear(g) + 0.0722 * srgb_to_linear(b);
}

// 1 to 21; 4.5 is the least for text of this size
inline double contrast_ratio(std::uint32_t a, std::uint32_t b) {
	const double la = relative_luminance(a), lb = relative_luminance(b);
	return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

// `over` at `alpha` on `under`, as a colour
inline std::uint32_t blend_rgb(std::uint32_t under, std::uint32_t over, double alpha) {
	auto channel = [&](int shift) {
		const double u = static_cast<double>((under >> shift) & 255), o = static_cast<double>((over >> shift) & 255);
		return static_cast<std::uint32_t>(std::lround(u * (1.0 - alpha) + o * alpha)) & 255u;
	};
	return (channel(16) << 16) | (channel(8) << 8) | channel(0);
}

// What a chip's fill comes to on `surface` for text of colour `ink`
inline std::uint32_t chip_fill_rgb(std::uint32_t surface, std::uint32_t ink) {
	return blend_rgb(blend_rgb(surface, kRgbPage, kChipUnderlayAlpha), ink, kChipTintAlpha);
}

} // namespace dm
