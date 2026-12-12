// The amber filament: the title's progress bar, and the same look bent into the rail's progress ring, plus the
// sparkline that goes with it. Drawn entirely with the kit's DrawList (no shader of its own): see filament.cpp
// for how the glow, the bright head and the shimmer are made.
#pragma once

#include "../core/downloads.hpp"
#include "../core/speed_history.hpp"
#include "gfx/draw_list.hpp"

#include <vector>

namespace dm::ui {

struct FilamentSpec {
	dl::Look look = dl::Look::Active;
	float fraction = 0.0f;   // how far, 0..1 (as shown: the caller smooths it)
	float phase = 0.0f;      // how far the shimmer has travelled: pixels on a bar, radians on a ring. The caller adds
	                         // dl::shimmer_speed(rate) * dt each frame, so a faster transfer shimmers faster
	float rate = 0.0f;       // 0..1 from dl::rate_class: how bright and long the shimmer is. 0: no shimmer at all
	float settle = 0.0f;     // Done: 0 as it completes .. 1 settled into a solid line
	float time = 0.0f;       // seconds, for the waiting pulse and the unpacking sweep
	bool reduced = false;    // Reduce motion: nothing travels or pulses
	float dim = 0.0f;        // the card's focus-depth dimming (DepthScope::dim)
};

// A bar `width` wide centred on y = cy. The track is 8 px, the filament 4 px, the bloom reaches about 14 px
// above and below. Keep text at least 20 px away.
void draw_filament_bar(hui::gfx::DrawList &list, float x, float cy, float width, const FilamentSpec &spec);

// The same look as an arc starting at 12 o'clock (radius 27: the rail's ring). `on_light` is 0..1: how much the
// ring sits on the amber pill, where the filament turns dark so it can still be seen.
void draw_filament_ring(hui::gfx::DrawList &list, float cx, float cy, float radius, const FilamentSpec &spec, float on_light);

struct SparkSpec {
	hui::gfx::Rect area;      // the plot
	double ceiling = 1.0;     // bytes per second at the top of the plot
	float scroll_s = 0.0f;    // seconds since the newest point arrived: the plot slides left by it
};
// The last 60 seconds: grid lines, a soft amber fill under an amber line, a glow along it and a bright dot at the
// newest point. Gaps (gap_before) break the line.
void draw_sparkline(hui::gfx::DrawList &list, const std::vector<SparkPoint> &points, const SparkSpec &spec);

} // namespace dm::ui
