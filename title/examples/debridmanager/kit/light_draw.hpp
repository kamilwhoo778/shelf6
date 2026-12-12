// Debrid Manager - what the amber focus light does to the surfaces the screens draw (core/light.hpp says where the light is).
//
//   light_surface(): after a card's (or a panel's) surface and before its content, so the text sits on top: the card the light is on
//                    gets a faint warm rim from its top edge; the others within kSheenRange get a soft warm sheen from the side that
//                    faces the light, fading with the distance.
//   button_glow():   a soft glow around a focused button in a dialog (a few small shapes' worth: one draw), under the button.
//
// Tints of the accent only, at low alpha: text colours stay as they are, and a sheen never lifts a surface by more than a few levels.
#pragma once

#include "../core/contrast.hpp"
#include "../core/light.hpp"
#include "gfx/draw_list.hpp"
#include "theme.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <string_view>

namespace dm::ui {

constexpr float kRimAlpha = 0.11f;      // the lit card's top edge
constexpr float kRimDepth = 50.0f;      // ... and how far down it reaches: the title is in it, the chips at the bottom are not
constexpr float kSheenAlpha = 0.10f;    // the edge of a neighbour that faces the light (at the light's full presence)
constexpr float kSheenDepthX = 150.0f;  // how far the sheen reaches into a card from its side, px: the text starts at about 120, so it
constexpr float kSheenDepthY = 28.0f;   // sits on a surface that is hardly lit (4.5:1 holds), and from the top or the bottom edge

inline void light_surface(hui::gfx::DrawList &list, const FocusLight &light, const hui::gfx::Rect &r, float radius) {
	const Sheen s = light.on({r.x, r.y, r.w, r.h});
	const float gain = light.gain();
	const hui::gfx::Color amber = tokens().accent;
	if (s.self > 0.01f) {
		// the light catching the rim: from the top edge, gone a little way down
		const float a = kRimAlpha * s.self * light.presence() * gain;
		list.gradient_rect({r.x, r.y, r.w, std::min(r.h, kRimDepth)}, radius, amber.with_alpha(a), amber.with_alpha(0.0f));
	}
	const float near = kSheenAlpha * s.amount * (1.0f - s.self) * gain;
	if (near < 0.004f)
		return;
	// the edge that faces the light is lit and the light fades into the card
	const hui::gfx::Color lit = amber.with_alpha(near), none = amber.with_alpha(0.0f);
	if (s.dx != 0.0f) {
		const float depth = std::min(r.w, kSheenDepthX);
		if (s.dx < 0.0f)
			list.gradient_rect_h({r.x, r.y, depth, r.h}, radius, lit, none);
		else
			list.gradient_rect_h({r.x + r.w - depth, r.y, depth, r.h}, radius, none, lit);
	} else {
		const float depth = std::min(r.h, kSheenDepthY);
		if (s.dy < 0.0f)
			list.gradient_rect({r.x, r.y, r.w, depth}, radius, lit, none);
		else
			list.gradient_rect({r.x, r.y + r.h - depth, r.w, depth}, radius, none, lit);
	}
}

// The fill of a chip (a state, a kind, a drive) behind its text, which is `ink`: the page's near-black first, then the ink's own tint
// (core/contrast.hpp has the numbers and the host test that the text reads on it at 4.5:1 on the brightest surface a chip sits on)
inline void chip_fill(hui::gfx::DrawList &list, const hui::gfx::Rect &r, float radius, hui::gfx::Color ink) {
	list.rounded_rect(r, radius, tokens().page.with_alpha(static_cast<float>(kChipUnderlayAlpha)));
	list.rounded_rect(r, radius, ink.with_alpha(static_cast<float>(kChipTintAlpha)));
}

// Under a focused button of a dialog (the button, its ring and its label are drawn after): the glow fills the gap round it
inline void button_glow(hui::gfx::DrawList &list, const hui::gfx::Rect &r, float radius, float amount) {
	if (amount < 0.01f)
		return;
	list.shadow(r, radius, 44.0f, tokens().accent.with_alpha(0.28f * amount));
}

// paint.button(), with the glow under it when it has the pad (not when it is disabled)
inline void lit_button(hui::gfx::DrawList &list, hui::ui::Painter &paint, const hui::gfx::Rect &r, std::string_view label, hui::ui::ButtonKind kind,
                       const hui::ui::Look &look) {
	if (!look.disabled)
		button_glow(list, r, 20.0f, look.focus);
	paint.button(r, label, kind, look);
}

} // namespace dm::ui
