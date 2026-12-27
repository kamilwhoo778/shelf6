// Debrid Manager - a question with two buttons on a glass panel over the dimmed screen: a heading, a few lines and the answers. The
// Settings screen (sign out) and the question at the start (a newer version is out) draw it; each keeps its own focus and presence.
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "light_draw.hpp"
#include "section.hpp"
#include "theme.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace dm::ui {

struct Confirm {
	std::string heading, body, yes, no;
	bool danger = false;   // the yes button removes something: it is red, and the no button is the strong one
};

// `amount` is the panel's Presence, `focus` the button that has the pad (0 yes, 1 no)
inline void draw_confirm_panel(hui::gfx::DrawList &list, const SectionContext &context, std::uint32_t glass, const Confirm &confirm, int focus, float amount) {
	using hui::gfx::Align;
	using hui::gfx::Rect;
	using hui::ui::ButtonKind;
	using hui::ui::Look;
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context.fonts;
	const float a = util::shown(amount);
	util::veil(list, a);
	const float w = 900.0f, inner = w - 80.0f;
	const std::vector<std::string> body_lines = fonts.regular.font->wrap(confirm.body, 26.0f, inner);
	const float h = 122.0f + 36.0f * static_cast<float>(body_lines.size()) + 28.0f + 64.0f + 40.0f - 6.0f;
	const Rect r{(util::kScreenW - w) / 2.0f, (util::kScreenH - h) / 2.0f - 20.0f, w, h};
	util::push_panel(list, r, a, context.reduced_motion);
	hui::ui::Painter paint(list, fonts, context.glass_theme, glass);
	util::glass_panel(list, paint, context.glass_theme, r, util::kGlassCover);
	util::panel_content(list, a);   // the backing leads, the content follows
	const float x = r.x + 40.0f;
	hui::ui::text(list, fonts.display, confirm.heading, x, r.y + 70.0f, 36.0f, k.text);
	float y = r.y + 122.0f;
	for (const std::string &part : body_lines) {
		hui::ui::text(list, fonts.regular, part, x, y, 26.0f, k.muted);
		y += 36.0f;
	}
	const float by = r.y + r.h - 40.0f - 64.0f;
	const float yw = std::max(220.0f, fonts.semibold.measure(confirm.yes, 26.0f) + 64.0f);
	const float nw = std::max(220.0f, fonts.semibold.measure(confirm.no, 26.0f) + 64.0f);
	const Rect yes{x, by, yw, 64.0f};
	const bool yes_on = focus == 0;
	if (confirm.danger) {
		list.bordered_rect(yes, context.glass_theme.radius, yes_on ? k.danger : k.danger.with_alpha(0.10f), 1.5f, k.danger.with_alpha(yes_on ? 1.0f : 0.6f));
		hui::ui::text(list, fonts.semibold, confirm.yes, yes.cx(), util::baseline(yes.cy(), 26.0f), 26.0f, yes_on ? k.accent_text : k.danger, Align::center);
		paint.focus_ring(yes, context.glass_theme.radius, yes_on ? 1.0f : 0.0f);
	} else {
		lit_button(list, paint, yes, confirm.yes, ButtonKind::primary, Look{yes_on ? 1.0f : 0.0f, 0.0f, false});
	}
	lit_button(list, paint, {x + yw + 20.0f, by, nw, 64.0f}, confirm.no, confirm.danger ? ButtonKind::primary : ButtonKind::secondary, Look{focus == 1 ? 1.0f : 0.0f, 0.0f, false});
	list.pop_transform();
	list.pop_opacity();
}

} // namespace dm::ui
