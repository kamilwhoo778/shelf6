// Debrid Manager - small drawing helpers the screens share (debrid-manager: Task 8, and Polish P3: glass_panel is now the one copy
// every section uses). They live in dm::ui::util so a file that has its own helper of the same name never sees two of a name.
#pragma once

#include "../core/motion.hpp"
#include "gfx/draw_list.hpp"
#include "theme.hpp"
#include "ui/fonts.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <string>

namespace dm::ui::util {

inline constexpr float kScreenW = hui::gfx::kVirtualWidth, kScreenH = hui::gfx::kVirtualHeight;

// Where the text of a given size sits when it is to be centred on cy
inline float baseline(float cy, float size) { return cy + size * 0.36f; }

inline float smooth01(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

inline std::string fitted(const hui::ui::FontRef &font, const std::string &text, float size, float width) {
	return font.font->fit(text, size, width);
}

// How much graphite covers the frosted glass of the big floating cards (sign-in, folder picker, text viewer, dialogs): about
// 3/4, so the landscape shows through softly blurred. Whatever sits beneath fades back while one is open (kUnderFade), or its
// icons would show through as blobs.
constexpr float kGlassCover = 0.72f;
constexpr float kUnderFade = 0.82f;   // how far the section beneath dims (0..1) when the glass is fully up

// A floating panel on the overlay list: frosted glass (the kit blurs what the frame drew behind it before the glass copy:
// the landscape, the cards, and the full-screen art of the Install details when that draws into App's `behind` list), then
// graphite over it. `cover` is how much graphite: 0.94 hides the icons of the cards behind (they would show as blurred
// blobs); a panel that wants the frosted picture to read passes less.
inline void glass_panel(hui::gfx::DrawList &list, hui::ui::Painter &paint, const hui::ui::Theme &theme, const hui::gfx::Rect &r, float cover = 0.94f) {
	paint.panel(r);
	list.rounded_rect(r, theme.radius_card, tokens().card.with_alpha(cover));
}

// debrid-manager: Polish P2. How much of a panel is shown, for a Presence (core/motion.hpp): its spring may swing a hair past 1
inline float shown(float amount) { return std::clamp(amount, 0.0f, 1.0f); }

// A panel opens: it fades in and grows from 96% to 100% about its own centre (Reduce motion: the fade alone), and closes the same
// way in reverse, faster. Pushes one opacity and one transform: end with list.pop_transform(); list.pop_opacity();
inline void push_panel(hui::gfx::DrawList &list, const hui::gfx::Rect &r, float amount, bool reduced) {
	const float a = shown(amount);
	list.push_opacity(backing_alpha(a));
	list.push_transform(panel_scale(a, reduced), r.cx(), r.cy(), 0.0f, 0.0f);
}

// After the backing is drawn: what follows (the text and the buttons) comes in behind it
inline void panel_content(hui::gfx::DrawList &list, float amount) {
	list.pop_opacity();
	list.push_opacity(content_alpha(shown(amount)));
}

// The dark veil behind a dialog
inline void veil(hui::gfx::DrawList &list, float amount) {
	list.rounded_rect({0.0f, 0.0f, kScreenW, kScreenH}, 0.0f, hui::gfx::Color{0.02f, 0.025f, 0.03f, 0.62f * backing_alpha(shown(amount))});
}

// Utf-8: drop the last character
inline void pop_character(std::string &s) {
	if (s.empty())
		return;
	size_t i = s.size() - 1;
	while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80)
		i--;
	s.erase(i);
}

inline int character_count(const std::string &s) {
	int n = 0;
	for (unsigned char c : s)
		if ((c & 0xC0) != 0x80)
			n++;
	return n;
}

// One file: a page with two lines on it
inline void draw_file_glyph(hui::gfx::DrawList &l, float cx, float cy, hui::gfx::Color c) {
	l.bordered_rect({cx - 18.0f, cy - 24.0f, 36.0f, 48.0f}, 6.0f, c.with_alpha(0.16f), 2.5f, c);
	l.line(cx - 9.0f, cy - 4.0f, cx + 9.0f, cy - 4.0f, 2.5f, c);
	l.line(cx - 9.0f, cy + 8.0f, cx + 9.0f, cy + 8.0f, 2.5f, c);
}

// A folder, drawn small: a tab and a body
inline void draw_folder_glyph(hui::gfx::DrawList &l, float cx, float cy, hui::gfx::Color c) {
	l.rounded_rect({cx - 19.0f, cy - 15.0f, 20.0f, 9.0f}, 4.0f, c.with_alpha(0.85f));
	l.rounded_rect({cx - 21.0f, cy - 10.0f, 42.0f, 28.0f}, 6.0f, c);
}

} // namespace dm::ui::util
