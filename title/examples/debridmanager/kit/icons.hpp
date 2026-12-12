// Debrid Manager - the rail's icons and the flat 2D mark, drawn from the kit's shapes so they stay sharp at
// any size and take any colour.
#pragma once

#include "../core/shell_model.hpp"
#include "gfx/draw_list.hpp"
#include "ui/fonts.hpp"

namespace dm::ui {

// A section's icon, centred on (cx, cy) in a box of `size` pixels. The providers are monograms in a rounded
// square; Downloads is an arrow into a tray, Install a package, Settings a gear.
void draw_section_icon(hui::gfx::DrawList &list, const hui::ui::Fonts &fonts, SectionId id, float cx, float cy, float size,
                       hui::gfx::Color color);

// A warning triangle with an exclamation mark
void draw_warning_icon(hui::gfx::DrawList &list, float cx, float cy, float size, hui::gfx::Color color);

// The emblem in 2D (a D with three strands that merge into one bar), for the rail header. `size` is its height.
void draw_mark_flat(hui::gfx::DrawList &list, float cx, float cy, float size, hui::gfx::Color color);

} // namespace dm::ui
