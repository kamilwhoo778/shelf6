// The amber filament and the sparkline.
//
// How the filament is made (all with DrawList shapes; the kit's soft "shadow" shape and gradient rectangles are
// enough, so there is no shader of our own):
//   track     a dark graphite groove, 12 px, with a clear rim so a short progress still shows the full length.
//   bloom     two soft "shadow" shapes the length of the filled part, one wide and faint (18 px of falloff, three
//             times the wire), one tight and brighter (7 px): together they read as light spilling out of the wire.
//   filament  a 6 px rounded gradient from deep amber at the start to hot amber at the head, with a 2.4 px
//             white-hot core that brightens toward the head.
//   head      a wide soft glow, a hot dot and a white centre at the progress point.
//   shimmer   bright bands (a gradient up, a gradient down, a white-hot core and a glow) about 100 to 200 px long,
//             spaced 240 px apart, clipped to the filled part. All pulses move with one phase the caller advances at dl::shimmer_speed(speed), so the
//             shimmer is faster when the transfer is. With no rate (paused, Reduce motion) none are drawn.
// The other looks reuse the parts: waiting is dashes with one slow pulse, paused a dull wire with no light, failed
// a danger-coloured wire with a break, done a green wire that settles to a solid line, unpacking with no size a
// short filament sweeping back and forth.
#include "filament.hpp"

#include "depth.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cmath>

namespace dm::ui {

using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::mix;
using hui::gfx::Rect;

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kTrackH = 12.0f;
constexpr float kWire = 6.0f;
constexpr float kPulseSpacing = 240.0f;

float smooth01(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

struct Palette {
	Color deep, base, hot, white;
};

Palette amber_palette() {
	const Tokens &k = tokens();
	return {Color::rgb(0xb27a2e), k.accent, Color::rgb(0xffdf9e), Color::rgb(0xfff6e2)};
}

// One pulse of the shimmer on a bar: a bright band that rises to the centre and falls again, with a white-hot core
// and a glow, taller than the wire so it reads from across the room
void pulse(DrawList &l, float c, float cy, float half, float alpha, const Palette &p, float dim) {
	if (alpha <= 0.01f)
		return;
	const Color clear = dimmed(p.white, dim).with_alpha(0.0f);
	const Color peak = dimmed(p.white, dim).with_alpha(alpha);
	const float h = kWire + 2.0f;
	l.shadow({c - half * 0.35f, cy - kWire / 2.0f, half * 0.7f, kWire}, 3.0f, 16.0f, dimmed(p.hot, dim).with_alpha(0.55f * alpha));
	l.gradient_rect_h({c - half, cy - h / 2.0f, half, h}, 0.0f, clear, peak);
	l.gradient_rect_h({c, cy - h / 2.0f, half, h}, 0.0f, peak, clear);
	const Color core = dimmed(Color::rgb(0xffffff), dim);
	l.gradient_rect_h({c - half * 0.55f, cy - 1.4f, half * 0.55f, 2.8f}, 0.0f, core.with_alpha(0.0f), core.with_alpha(alpha));
	l.gradient_rect_h({c, cy - 1.4f, half * 0.55f, 2.8f}, 0.0f, core.with_alpha(alpha), core.with_alpha(0.0f));
}

void draw_track(DrawList &l, float x, float cy, float w, float dim) {
	const Tokens &k = tokens();
	const Rect r{x, cy - kTrackH / 2.0f, w, kTrackH};
	l.bordered_rect(r, kTrackH / 2.0f, dimmed(Color::rgb(0x0c0f14, 0.98f), dim), 1.5f, dimmed(k.line, dim).with_alpha(1.0f));
}

// The wire of a filament from x to x+len: a gradient between two colours, with an optional white-hot core
void wire(DrawList &l, float x, float cy, float len, float thick, Color from, Color to, float core_alpha, const Palette &p, float dim) {
	if (len <= 0.5f)
		return;
	l.gradient_rect_h({x, cy - thick / 2.0f, len, thick}, thick / 2.0f, dimmed(from, dim), dimmed(to, dim));
	if (core_alpha > 0.01f && len > 6.0f)
		l.gradient_rect_h({x + 2.0f, cy - 1.2f, len - 4.0f, 2.4f}, 1.2f, dimmed(p.white, dim).with_alpha(0.0f),
		                  dimmed(p.white, dim).with_alpha(core_alpha));
}

void bloom(DrawList &l, float x, float cy, float len, Color c, float strength, float dim) {
	if (len <= 0.5f || strength <= 0.01f)
		return;
	const Rect core{x, cy - kWire / 2.0f, len, kWire};
	l.shadow(core, kWire / 2.0f, 3.0f * kWire, dimmed(c, dim).with_alpha(0.42f * strength));
	l.shadow(core, kWire / 2.0f, 7.0f, dimmed(c, dim).with_alpha(0.42f * strength));
}

void head(DrawList &l, float hx, float cy, float strength, const Palette &p, float dim) {
	if (strength <= 0.01f)
		return;
	l.shadow({hx - 7.0f, cy - 7.0f, 14.0f, 14.0f}, 7.0f, 24.0f, dimmed(p.hot, dim).with_alpha(0.85f * strength));
	l.circle(hx, cy, 7.2f, dimmed(p.hot, dim).with_alpha(strength));
	l.circle(hx, cy, 3.8f, dimmed(p.white, dim).with_alpha(strength));
}

void bar_active(DrawList &l, float x, float cy, float w, const FilamentSpec &s, float length_fraction) {
	const Palette p = amber_palette();
	const float len = std::clamp(length_fraction * w, 6.0f, w);
	bloom(l, x, cy, len, p.base, 1.0f, s.dim);
	wire(l, x, cy, len, kWire, p.deep, p.hot, 0.85f, p, s.dim);
	if (s.rate > 0.0f && !s.reduced) {
		// every pulse moves with the same phase; they are clipped to the filled part so they appear at its start
		// and are swallowed by the head
		const float half = 52.0f + 56.0f * s.rate;
		const float alpha = 0.62f + 0.38f * s.rate;
		l.push_clip({x, cy - 20.0f, len, 40.0f});
		const float first = std::fmod(s.phase, kPulseSpacing) - half;
		for (float c = first; c - half < len; c += kPulseSpacing)
			pulse(l, x + c, cy, half, alpha, p, s.dim);
		l.pop_clip();
	}
	head(l, x + len - 1.0f, cy, 1.0f, p, s.dim);
}

void bar_waiting(DrawList &l, float x, float cy, float w, const FilamentSpec &s) {
	const Tokens &k = tokens();
	const Palette p = amber_palette();
	// dashes on the track; one slow pulse of amber passes along them (still under Reduce motion)
	const float step = 20.0f;
	const int n = static_cast<int>(std::floor((w - 4.0f) / step));
	const float c = s.reduced ? -1000.0f : x + std::fmod(s.time * 70.0f, w + 200.0f) - 100.0f;
	for (int i = 0; i < n; i++) {
		const float dx = x + 4.0f + static_cast<float>(i) * step;
		const float t = (dx + 6.0f - c) / 74.0f;
		const float b = std::exp(-t * t);
		const Color col = mix(k.control.with_alpha(0.5f), p.base.with_alpha(0.95f), b);
		l.rounded_rect({dx, cy - 2.0f, 12.0f, 4.0f}, 2.0f, dimmed(col, s.dim));
		if (b > 0.25f)
			l.shadow({dx, cy - 2.0f, 12.0f, 4.0f}, 2.0f, 10.0f, dimmed(p.base, s.dim).with_alpha(0.22f * b));
	}
}

void bar_paused(DrawList &l, float x, float cy, float w, const FilamentSpec &s) {
	const Tokens &k = tokens();
	const Palette p = amber_palette();
	const float len = std::clamp(s.fraction * w, 0.0f, w);
	const Color dull = mix(p.base, k.control, 0.55f);
	if (len > 1.0f) {
		l.shadow({x, cy - 2.0f, len, 4.0f}, 2.0f, 8.0f, dimmed(dull, s.dim).with_alpha(0.08f));
		l.rounded_rect({x, cy - 2.2f, len, 4.4f}, 2.2f, dimmed(dull, s.dim).with_alpha(0.9f));
	}
	// a hollow head: not moving
	l.ring(x + std::max(len, 4.0f), cy, 6.5f, 2.4f, dimmed(dull, s.dim).with_alpha(0.95f));
}

void bar_failed(DrawList &l, float x, float cy, float w, const FilamentSpec &s) {
	const Tokens &k = tokens();
	const float len = std::clamp(s.fraction * w, 0.0f, w);
	const Color c = k.danger;
	if (len > 1.0f) {
		l.shadow({x, cy - 2.5f, len, 5.0f}, 2.5f, 12.0f, dimmed(c, s.dim).with_alpha(0.24f));
		l.rounded_rect({x, cy - 2.5f, len, 5.0f}, 2.5f, dimmed(c, s.dim));
	}
	// where it broke: a short upright mark
	const float bx = x + std::max(len, 2.0f);
	l.shadow({bx - 2.0f, cy - 11.0f, 4.0f, 22.0f}, 2.0f, 11.0f, dimmed(c, s.dim).with_alpha(0.4f));
	l.rounded_rect({bx - 2.0f, cy - 11.0f, 4.0f, 22.0f}, 2.0f, dimmed(c, s.dim));
}

void bar_done(DrawList &l, float x, float cy, float w, const FilamentSpec &s) {
	const Tokens &k = tokens();
	const Palette p = amber_palette();
	const float settle = smooth01(s.settle);
	const Color ok = k.success;
	const Color deep = mix(mix(ok, Color{0, 0, 0, 1}, 0.30f), ok, settle);
	const Color tip = mix(mix(ok, Color::rgb(0xeafff0), 0.55f), ok, settle);
	const float thick = kWire - 2.5f * settle;
	bloom(l, x, cy, w, ok, 0.85f * (1.0f - settle) + 0.18f * settle, s.dim);
	l.gradient_rect_h({x, cy - thick / 2.0f, w, thick}, thick / 2.0f, dimmed(deep, s.dim), dimmed(tip, s.dim));
	if (settle < 0.99f)
		head(l, x + w - 1.0f, cy, 1.0f - settle, Palette{p.deep, ok, mix(ok, Color::rgb(0xeafff0), 0.6f), Color::rgb(0xf4fff7)}, s.dim);
}

void bar_sweep(DrawList &l, float x, float cy, float w, const FilamentSpec &s) {
	const Palette p = amber_palette();
	const float seg = std::max(90.0f, w * 0.28f);
	const float phase = s.reduced ? 0.5f : 0.5f - 0.5f * std::cos(s.time * 2.0f * kPi / 2.0f);
	const float sx = x + phase * (w - seg);
	bloom(l, sx, cy, seg, p.base, 1.0f, s.dim);
	wire(l, sx, cy, seg, kWire, p.deep.with_alpha(0.0f), p.hot, 0.85f, p, s.dim);
	head(l, sx + seg - 1.0f, cy, 1.0f, p, s.dim);
}

} // namespace

void draw_filament_bar(DrawList &l, float x, float cy, float w, const FilamentSpec &s) {
	draw_track(l, x, cy, w, s.dim);
	switch (s.look) {
	case dl::Look::Active: bar_active(l, x, cy, w, s, s.fraction); break;
	case dl::Look::Waiting: bar_waiting(l, x, cy, w, s); break;
	case dl::Look::Paused: bar_paused(l, x, cy, w, s); break;
	case dl::Look::Failed: bar_failed(l, x, cy, w, s); break;
	case dl::Look::Done: bar_done(l, x, cy, w, s); break;
	case dl::Look::Indeterminate: bar_sweep(l, x, cy, w, s); break;
	}
}

// ---------- the ring ----------

void draw_filament_ring(DrawList &l, float cx, float cy, float radius, const FilamentSpec &s, float on_light) {
	const Tokens &k = tokens();
	const Palette p = amber_palette();
	const float light = std::clamp(on_light, 0.0f, 1.0f);
	// the groove
	l.ring(cx, cy, radius, 3.0f, mix(k.line, k.accent_text, light).with_alpha(0.55f));
	if (s.fraction <= 0.004f)
		return;
	const float sweep = std::max(s.fraction, 0.03f) * 2.0f * kPi;
	const float outer = radius + 1.5f, thick = 4.4f, mid = outer - thick / 2.0f;
	// on the amber pill the wire is dark so it can be seen, and there is no light to spill
	const Color wire_color = mix(p.base, k.accent_text, light);
	const float glow = 1.0f - light;
	// the bloom: three stacked arcs, each wider and fainter (arcs have no soft edge of their own)
	l.arc(cx, cy, outer + 5.0f, thick + 10.0f, 0.0f, sweep, p.base.with_alpha(0.07f * glow), true);
	l.arc(cx, cy, outer + 3.0f, thick + 6.0f, 0.0f, sweep, p.base.with_alpha(0.12f * glow), true);
	l.arc(cx, cy, outer + 1.5f, thick + 3.0f, 0.0f, sweep, p.base.with_alpha(0.22f * glow), true);
	l.arc(cx, cy, outer, thick, 0.0f, sweep, wire_color, true);
	l.arc(cx, cy, mid + 0.9f, 1.8f, 0.0f, sweep, mix(p.hot, p.base, light).with_alpha(0.55f * glow + 0.25f), true);
	// the shimmer: pulses travelling along the filled arc
	if (s.rate > 0.0f && !s.reduced) {
		const float spacing = 1.7f, half = 0.20f + 0.14f * s.rate;
		const float alpha = 0.55f + 0.40f * s.rate;
		const float first = std::fmod(s.phase, spacing) - half;
		for (float c = first; c - half < sweep; c += spacing) {
			const float a0 = std::max(0.0f, c - half), a1 = std::min(sweep, c + half);
			if (a1 <= a0)
				continue;
			l.arc(cx, cy, outer, thick, a0, a1 - a0, p.hot.with_alpha(0.35f * alpha), false);
			const float inner = half * 0.5f;
			const float b0 = std::max(0.0f, c - inner), b1 = std::min(sweep, c + inner);
			if (b1 > b0)
				l.arc(cx, cy, outer, thick, b0, b1 - b0, p.white.with_alpha(0.85f * alpha), false);
		}
	}
	// the head
	const float hx = cx + std::sin(sweep) * mid, hy = cy - std::cos(sweep) * mid;
	l.shadow({hx - 3.0f, hy - 3.0f, 6.0f, 6.0f}, 3.0f, 10.0f, p.hot.with_alpha(0.7f * glow));
	l.circle(hx, hy, 3.4f, mix(p.hot, p.white, light));
	l.circle(hx, hy, 1.7f, p.white);
}

// ---------- the sparkline ----------

void draw_sparkline(DrawList &l, const std::vector<SparkPoint> &points, const SparkSpec &spec) {
	const Tokens &k = tokens();
	const Palette p = amber_palette();
	const Rect a = spec.area;
	const float bottom = a.y + a.h;
	// grid: the floor, and a line at half and at the top of the scale
	l.rounded_rect({a.x, bottom - 1.5f, a.w, 1.5f}, 0.75f, k.line.with_alpha(0.9f));
	l.rounded_rect({a.x, a.y + a.h * 0.5f - 0.5f, a.w, 1.0f}, 0.5f, k.line.with_alpha(0.35f));
	l.rounded_rect({a.x, a.y, a.w, 1.0f}, 0.5f, k.line.with_alpha(0.35f));
	if (points.empty())
		return;

	const float per_second = a.w / 60.0f;
	const float top_room = 6.0f;
	const auto x_of = [&](float age) { return a.x + a.w - (age + spec.scroll_s) * per_second; };
	const auto y_of = [&](double bps) {
		const double f = spec.ceiling > 0.0 ? std::clamp(bps / spec.ceiling, 0.0, 1.0) : 0.0;
		return bottom - 3.0f - static_cast<float>(f) * (a.h - 3.0f - top_room);
	};

	// points oldest first (the series' order is oldest first, ages falling); a flat tail carries the newest value to
	// the right edge while the plot slides
	struct P {
		float x, y;
		bool gap;
	};
	std::vector<P> pts;
	for (const SparkPoint &sp : points)
		pts.push_back({x_of(sp.age_s), y_of(sp.bps), sp.gap_before});
	if (!pts.empty() && pts.back().x < a.x + a.w - 0.5f)
		pts.push_back({a.x + a.w, pts.back().y, false});

	l.push_clip({a.x - 1.0f, a.y - 12.0f, a.w + 2.0f, a.h + 14.0f});
	// the soft fill under each joined stretch: thin columns fading toward the floor
	for (size_t i = 1; i < pts.size(); i++) {
		if (pts[i].gap)
			continue;
		const P &p0 = pts[i - 1], &p1 = pts[i];
		const float x0 = std::max(p0.x, a.x), x1 = std::min(p1.x, a.x + a.w);
		for (float cx = x0; cx < x1; cx += 3.0f) {
			const float w = std::min(3.0f, x1 - cx);
			const float t = p1.x > p0.x ? (cx + w * 0.5f - p0.x) / (p1.x - p0.x) : 0.0f;
			const float y = p0.y + (p1.y - p0.y) * std::clamp(t, 0.0f, 1.0f);
			if (bottom - y < 1.0f)
				continue;
			l.gradient_rect({cx, y, w + 0.4f, bottom - y}, 0.0f, p.base.with_alpha(0.30f), p.base.with_alpha(0.015f));
		}
	}
	// the glow, then the line
	for (size_t i = 1; i < pts.size(); i++) {
		if (pts[i].gap)
			continue;
		l.line(pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, 10.0f, p.base.with_alpha(0.14f));
	}
	for (size_t i = 1; i < pts.size(); i++) {
		if (pts[i].gap)
			continue;
		l.line(pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, 3.6f, p.base);
	}
	// a point with a gap on both sides stands alone as a dot
	for (size_t i = 0; i < pts.size(); i++) {
		const bool gap_before = pts[i].gap, gap_after = i + 1 >= pts.size() || pts[i + 1].gap;
		if (gap_before && gap_after)
			l.circle(pts[i].x, pts[i].y, 3.2f, p.base);
	}
	// the newest point
	const P &last = pts.size() >= 2 && pts.back().x >= a.x + a.w - 0.5f ? pts[pts.size() - 2] : pts.back();
	l.shadow({last.x - 5.0f, last.y - 5.0f, 10.0f, 10.0f}, 5.0f, 14.0f, p.hot.with_alpha(0.7f));
	l.circle(last.x, last.y, 5.0f, p.hot);
	l.circle(last.x, last.y, 2.6f, p.white);
	l.pop_clip();
}

} // namespace dm::ui
