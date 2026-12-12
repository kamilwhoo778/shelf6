// Debrid Manager - "Graphite + Amber", the title's design language, as a kit theme.
//
// The tokens are the 1.x web UI's, so the title and the phone-era page share one identity:
// graphite surfaces, warm off-white text and one amber accent. The theme restyles every kit widget; the
// shell's own drawing reads the same tokens through tokens().
#pragma once

#include "gfx/draw_list.hpp"
#include "ui/theme.hpp"

namespace dm::ui {

struct Tokens {
	hui::gfx::Color page;        // #101215
	hui::gfx::Color card;        // #191d23
	hui::gfx::Color raised;      // #22272e
	hui::gfx::Color text;        // #f1f0eb
	hui::gfx::Color muted;       // #a9b0ba
	hui::gfx::Color line;        // #343b45
	hui::gfx::Color control;     // #657180
	hui::gfx::Color accent;      // #e8b86d
	hui::gfx::Color accent_text; // #17130d
	hui::gfx::Color danger;      // #f0a29b
	hui::gfx::Color success;     // #97c9ac
	hui::gfx::Color warn;        // #e8b86d
	hui::gfx::Color control_fill; // #5c6876 the fill of a secondary button (its label reads at 5:1; core/contrast.hpp)
};
const Tokens &tokens();

// The theme everything is drawn in: soft surfaces (a card on a drop shadow), radius 14, card radius 22,
// glass sounds, springs with omega 18 and damping 0.9.
const hui::ui::Theme &graphite_amber();
// The same theme with frosted-glass surfaces, for panels that float over the screen (menus, toasts, the
// details panel). Draw them on the overlay list with the frame's glass copy.
const hui::ui::Theme &graphite_amber_glass();
// The same, nearly clear: for a panel over full-screen art (the Install details). The graphite on its surface, 0 to 1.
constexpr float kClearGlassSurface = 0.08f;
const hui::ui::Theme &graphite_amber_glass_clear();

// The keyboard's keys: the raised graphite surface with a one pixel line and the text colour; amber stays with
// the focused key and Done (the kit takes a key's look from the theme's secondary and outline colours).
// (debrid-manager: Task 7: moved here from library_section.cpp so Downloads' password dialog shares it.)
hui::ui::Theme keyboard_theme(const hui::ui::Theme &base);

constexpr float kSpringOmega = 18.0f;
constexpr float kSpringDamping = 0.9f;

} // namespace dm::ui
