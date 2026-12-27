#include "icons.hpp"

#include <algorithm>
#include <cmath>

namespace dm::ui {

using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;

namespace {

constexpr float kPi = 3.14159265f;

void monogram(DrawList &list, const hui::ui::Fonts &fonts, const char *letter, float cx, float cy, float s, Color c) {
	const float side = s * 0.92f;
	list.bordered_rect({cx - side / 2, cy - side / 2, side, side}, side * 0.28f, Color{0, 0, 0, 0}, s * 0.075f, c);
	const float size = s * 0.52f;
	hui::ui::text(list, fonts.semibold, letter, cx, cy + size * 0.355f, size, c, hui::gfx::Align::center);
}

void downloads(DrawList &list, float cx, float cy, float s, Color c) {
	const float t = s * 0.085f;
	// the arrow
	list.line(cx, cy - s * 0.40f, cx, cy + s * 0.10f, t, c);
	list.line(cx - s * 0.20f, cy - s * 0.10f, cx, cy + s * 0.11f, t, c);
	list.line(cx + s * 0.20f, cy - s * 0.10f, cx, cy + s * 0.11f, t, c);
	// the tray
	list.line(cx - s * 0.36f, cy + s * 0.20f, cx - s * 0.36f, cy + s * 0.38f, t, c);
	list.line(cx - s * 0.36f, cy + s * 0.38f, cx + s * 0.36f, cy + s * 0.38f, t, c);
	list.line(cx + s * 0.36f, cy + s * 0.20f, cx + s * 0.36f, cy + s * 0.38f, t, c);
}

void package(DrawList &list, float cx, float cy, float s, Color c) {
	// an isometric box: the hexagon and the three edges that meet in front
	const float r = s * 0.46f, t = s * 0.075f;
	const float px[6] = {0.0f, 0.866f * r, 0.866f * r, 0.0f, -0.866f * r, -0.866f * r};
	const float py[6] = {-r, -0.5f * r, 0.5f * r, r, 0.5f * r, -0.5f * r};
	for (int i = 0; i < 6; i++) {
		const int j = (i + 1) % 6;
		list.line(cx + px[i], cy + py[i], cx + px[j], cy + py[j], t, c);
	}
	list.line(cx, cy, cx - 0.866f * r, cy - 0.5f * r, t, c);
	list.line(cx, cy, cx + 0.866f * r, cy - 0.5f * r, t, c);
	list.line(cx, cy, cx, cy + r, t, c);
}

void gear(DrawList &list, float cx, float cy, float s, Color c) {
	const float ring_r = s * 0.31f, ring_t = s * 0.13f;
	for (int i = 0; i < 8; i++) {
		const float a = static_cast<float>(i) * kPi / 4.0f;
		const float tx = cx + std::sin(a) * s * 0.395f, ty = cy - std::cos(a) * s * 0.395f;
		const float w = s * 0.17f, h = s * 0.16f;
		list.rotated_rect({tx - w / 2, ty - h / 2, w, h}, s * 0.03f, a, c);
	}
	list.ring(cx, cy, ring_r + ring_t * 0.5f, ring_t, c);
	list.ring(cx, cy, s * 0.085f, s * 0.06f, c);
}

} // namespace

void draw_section_icon(DrawList &list, const hui::ui::Fonts &fonts, SectionId id, float cx, float cy, float size, Color color) {
	switch (id) {
	case SectionId::TorBox: monogram(list, fonts, "T", cx, cy, size, color); break;
	case SectionId::RealDebrid: monogram(list, fonts, "R", cx, cy, size, color); break;
	case SectionId::Premiumize: monogram(list, fonts, "P", cx, cy, size, color); break;
	case SectionId::AllDebrid: monogram(list, fonts, "A", cx, cy, size, color); break;
	case SectionId::Browse:
		for (int i = 0; i < 4; ++i)
			list.rounded_rect({cx + size * (i % 2 * 0.46f - 0.42f), cy + size * (i / 2 * 0.46f - 0.42f), size * 0.38f, size * 0.38f}, size * 0.07f, color);
		break;
	case SectionId::Search: {
		// a magnifier: lens ring and a handle down to the right
		const float r = size * 0.27f, t = size * 0.085f;
		list.ring(cx - size * 0.08f, cy - size * 0.08f, r, t, color);
		list.line(cx - size * 0.08f + r * 0.72f, cy - size * 0.08f + r * 0.72f, cx + size * 0.38f, cy + size * 0.38f, t, color);
		break;
	}
	case SectionId::Downloads: downloads(list, cx, cy, size, color); break;
	case SectionId::Install: package(list, cx, cy, size, color); break;
	case SectionId::Settings: gear(list, cx, cy, size, color); break;
	}
}

void draw_warning_icon(DrawList &list, float cx, float cy, float size, Color color) {
	list.triangle({cx - size * 0.5f, cy - size * 0.46f, size, size * 0.92f}, color, size * 0.09f);
	list.line(cx, cy - size * 0.12f, cx, cy + size * 0.10f, size * 0.09f, color);
	list.circle(cx, cy + size * 0.26f, size * 0.055f, color);
}

void draw_mark_flat(DrawList &list, float cx, float cy, float size, Color color) {
	// The emblem's proportions: the D is 0.95 as wide as it is tall; bars and the bowl are 0.145 of its height
	const float h = size, w = size * 0.95f;
	const float bar = h * 0.145f;
	const float left = cx - w * 0.5f;
	const float top = cy - h * 0.5f;
	const float bowl_r = h * 0.5f;
	const float bowl_x = left + w - bowl_r; // where the straight bars end and the half circle begins
	// the D: two bars and a half ring
	list.rounded_rect({left, top, std::max(bowl_x - left, 1.0f), bar}, 0.0f, color);
	list.rounded_rect({left, top + h - bar, std::max(bowl_x - left, 1.0f), bar}, 0.0f, color);
	list.arc(bowl_x, cy, bowl_r, bar, 0.0f, kPi, color, false);
	// the strands: one straight bar into the wall, two that bend in from above and below and merge into it
	const float st = h * 0.112f;
	const float wall = left + w - bar * 1.05f;
	const float merge = left + w * 0.41f;
	const float dy = h * 0.185f;
	list.line(left, cy, wall, cy, st, color);
	list.line(left, cy - dy, left + w * 0.17f, cy - dy, st, color);
	list.line(left + w * 0.17f, cy - dy, merge, cy, st, color);
	list.line(left, cy + dy, left + w * 0.17f, cy + dy, st, color);
	list.line(left + w * 0.17f, cy + dy, merge, cy, st, color);
}

} // namespace dm::ui
