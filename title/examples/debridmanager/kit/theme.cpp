#include "theme.hpp"

#include "../core/contrast.hpp"

namespace dm::ui {

using hui::gfx::BackdropMode;
using hui::gfx::Color;

const Tokens &tokens() {
	// The values are in core/contrast.hpp, where the host tests measure the pairs that are drawn
	static const Tokens t{
	    Color::rgb(kRgbPage),   Color::rgb(kRgbCard),   Color::rgb(kRgbRaised),   Color::rgb(kRgbText),
	    Color::rgb(kRgbMuted),  Color::rgb(kRgbLine),   Color::rgb(kRgbControl),  Color::rgb(kRgbAccent),
	    Color::rgb(kRgbAccentText), Color::rgb(kRgbDanger), Color::rgb(kRgbSuccess), Color::rgb(kRgbAccent),
	    Color::rgb(kRgbControlFill),
	};
	return t;
}

namespace {

hui::ui::Theme make(hui::ui::SurfaceStyle style) {
	const Tokens &k = tokens();
	hui::ui::Theme t{};
	t.id = "graphite_amber";
	t.name = "Graphite + Amber";
	t.family = "Amber light in graphite";
	t.summary = "Dark brushed graphite, warm off-white text and one amber accent that marks focus and activity";

	// The page: slow graphite fog (the shell draws the landscape over it)
	t.backdrop.mode = BackdropMode::aurora;
	t.backdrop.colors[0] = Color::rgb(0x0b0d10);
	t.backdrop.colors[1] = Color::rgb(0x14171c);
	t.backdrop.colors[2] = Color::rgb(0x2a2f37);
	t.backdrop.colors[3] = Color::rgb(0x3a3328);
	t.page = k.page;
	t.page_text = k.text;
	t.page_text_muted = k.muted;

	t.surface = k.card;
	t.surface_high = k.raised;
	t.text = k.text;
	t.text_muted = k.muted;
	t.primary = k.accent;
	t.on_primary = k.accent_text;
	t.secondary = k.control_fill;   // a secondary button's fill: its label (text) reads on it at 5:1
	t.on_secondary = k.text;
	t.accent = k.accent;
	t.outline = k.line;
	t.focus = k.accent.with_alpha(0.9f);
	t.shadow = Color{0.0f, 0.0f, 0.0f, 0.5f};
	t.light = Color{1.0f, 1.0f, 1.0f, 0.10f};
	t.danger = k.danger;
	t.success = k.success;
	t.warning = k.warn;

	t.style = style;
	t.corner = hui::ui::Corner::round;
	t.radius = 14.0f;
	t.radius_card = 22.0f;
	t.border = style == hui::ui::SurfaceStyle::glass ? 0.0f : 1.0f;
	t.shadow_offset = 8.0f;
	t.shadow_blur = 24.0f;
	t.focus_width = 3.0f;
	t.focus_gap = 4.0f;

	t.heading = hui::ui::FontRole::display;
	t.label = hui::ui::FontRole::semibold;
	t.caps = false;
	t.tracking = 0.0f;

	t.omega = kSpringOmega;
	t.damping = kSpringDamping;
	t.sounds = hui::audio::SoundSet::glass;
	t.dark = true;
	return t;
}

} // namespace

const hui::ui::Theme &graphite_amber() {
	static const hui::ui::Theme theme = make(hui::ui::SurfaceStyle::soft);
	return theme;
}

// debrid-manager: Polish fix round 1 (S3). The glass for a panel that floats over full-screen art: the same frosted surface with a thin
// graphite surface (kClearGlassSurface), so the blurred hills and the warm glow of the picture come through. The panel adds its own frost on
// top, denser where its text is (install_section.cpp), to keep every line at 4.5:1 or better.
const hui::ui::Theme &graphite_amber_glass_clear() {
	static const hui::ui::Theme theme = [] {
		hui::ui::Theme t = make(hui::ui::SurfaceStyle::glass);
		t.surface = tokens().card.with_alpha(kClearGlassSurface);
		return t;
	}();
	return theme;
}

const hui::ui::Theme &graphite_amber_glass() {
	static const hui::ui::Theme theme = [] {
		hui::ui::Theme t = make(hui::ui::SurfaceStyle::glass);
		// frosted panels tint the blurred screen behind them with a little graphite
		t.surface = tokens().card.with_alpha(0.62f);
		return t;
	}();
	return theme;
}

hui::ui::Theme keyboard_theme(const hui::ui::Theme &base) {
	const Tokens &k = tokens();
	hui::ui::Theme t = base;
	t.style = hui::ui::SurfaceStyle::flat;
	t.secondary = k.raised;
	t.on_secondary = k.text;
	t.outline = k.line;
	t.border = 1.0f;
	t.button_border = 1.0f;
	return t;
}

} // namespace dm::ui
