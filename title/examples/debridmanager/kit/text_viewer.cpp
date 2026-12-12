// Debrid Manager - the scrollable text panel. See text_viewer.hpp.
#include "text_viewer.hpp"

#include "theme.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <cmath>

namespace dm::ui {

using hui::audio::Cue;
using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;
using hui::ui::Button;
using hui::ui::Painter;
using namespace util;

namespace {
constexpr float kPanelW = 1200.0f, kPanelH = 830.0f;
constexpr float kBulletIndent = 34.0f;
} // namespace

Rect TextViewer::panel_rect() { return {(kScreenW - kPanelW) / 2.0f, 100.0f, kPanelW, kPanelH}; }
Rect TextViewer::text_rect() {
	const Rect p = panel_rect();
	return {p.x + 56.0f, p.y + 112.0f, p.w - 56.0f - 76.0f, p.h - 112.0f - 40.0f};
}

void TextViewer::open(const std::string &title, const std::vector<std::string> &lines, float size) {
	open_ = true;
	title_ = title;
	size_ = std::max(24.0f, size);
	lines_.clear();
	const Rect T = text_rect();
	const hui::ui::FontRef &regular = context_.fonts.regular;
	for (const std::string &raw : lines) {
		if (raw.find_first_not_of(' ') == std::string::npos) {
			// a run of blank lines is one gap
			if (!lines_.empty() && lines_.back().kind != Line::Kind::Gap)
				lines_.push_back({Line::Kind::Gap, std::string(), true});
			continue;
		}
		if (raw.size() > 4 && raw.compare(0, 3, "== ") == 0 && raw.compare(raw.size() - 3, 3, " ==") == 0) {
			lines_.push_back({Line::Kind::Heading, raw.substr(3, raw.size() - 6), true});
			continue;
		}
		const bool bullet = raw.size() > 2 && (raw[0] == '-' || raw[0] == '*') && raw[1] == ' ';
		const std::string body = bullet ? raw.substr(2) : raw;
		// leading spaces are kept as a hanging indent no wider than the panel allows: licence texts are indented lists
		const std::vector<std::string> wrapped = regular.font->wrap(body, size_, T.w - (bullet ? kBulletIndent : 0.0f));
		bool first = true;
		for (const std::string &w : wrapped) {
			lines_.push_back({bullet ? Line::Kind::Bullet : Line::Kind::Text, w, first});
			first = false;
		}
	}
	scroll_.position.snap(0.0f);
	scroll_.position.target = 0.0f;
	hints_.clear();
	hints_.push_back({Button::dpad, "Scroll"});
	hints_.push_back({Button::l2, "Page", Button::r2});
}

float TextViewer::content_height() const {
	float h = 0.0f;
	for (const Line &l : lines_)
		h += l.kind == Line::Kind::Gap ? line_height() * 0.5f : (l.kind == Line::Kind::Heading ? line_height() * 1.25f : line_height());
	return h;
}

float TextViewer::max_scroll() const { return std::max(0.0f, content_height() - text_rect().h + 8.0f); }

void TextViewer::update(const SectionFrame &f) {
	const bool reduced = context_.reduced_motion;
	const float tau = reduced ? 0.0f : 0.07f;
	const float target = open_ ? 1.0f : 0.0f;
	amount_ = tau <= 0.0f ? target : ease_toward(amount_, target, f.dt, tau);
	if (open_ && f.focused) {
		using hui::Action;
		using hui::Direction;
		float t = scroll_.position.target;
		const float step = line_height() * 3.0f, page = text_rect().h - line_height() * 2.0f;
		if (f.pad.nav == Direction::down)
			t += step;
		else if (f.pad.nav == Direction::up)
			t -= step;
		if (f.pad.is_pressed(Action::jump_next))
			t += page;
		if (f.pad.is_pressed(Action::jump_prev))
			t -= page;
		t += f.pad.stick2_y * 1100.0f * f.dt;
		t = std::clamp(t, 0.0f, max_scroll());
		if (t != scroll_.position.target && std::fabs(t - scroll_.position.target) > 0.5f && f.pad.nav != Direction::none)
			f.feedback.play(Cue::tick);
		scroll_.position.target = t;
	}
	if (reduced)
		scroll_.position.snap(scroll_.position.target);
	scroll_.update(f.dt);
}

void TextViewer::draw(const SectionDraw &d) const {
	if (!visible())
		return;
	const Tokens &k = tokens();
	const float a = smooth01(amount_);
	DrawList &list = d.overlay;
	veil(list, a);
	const Rect P = panel_rect();
	list.push_opacity(a);
	list.push_transform(1.0f, P.cx(), P.cy(), 0.0f, (1.0f - a) * 24.0f);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, P, kGlassCover);
	hui::ui::text(list, context_.fonts.display, title_, P.x + 56.0f, P.y + 74.0f, 36.0f, k.text);
	list.rounded_rect({P.x + 40.0f, P.y + 96.0f, P.w - 80.0f, 2.0f}, 1.0f, k.line.with_alpha(0.7f));

	const Rect T = text_rect();
	list.push_clip({T.x - 8.0f, T.y, T.w + 16.0f, T.h});
	float y = T.y - scroll_.offset();
	const float lh = line_height();
	for (const Line &l : lines_) {
		float h = lh;
		if (l.kind == Line::Kind::Gap)
			h = lh * 0.5f;
		else if (l.kind == Line::Kind::Heading)
			h = lh * 1.25f;
		if (y + h >= T.y - 4.0f && y <= T.y + T.h + 4.0f) {
			const float base = y + size_ * 0.95f;
			switch (l.kind) {
			case Line::Kind::Text: hui::ui::text(list, context_.fonts.regular, l.text, T.x, base, size_, k.text); break;
			case Line::Kind::Bullet:
				if (l.first)
					list.circle(T.x + 8.0f, base - size_ * 0.34f, 5.0f, k.accent);
				hui::ui::text(list, context_.fonts.regular, l.text, T.x + kBulletIndent, base, size_, k.text);
				break;
			case Line::Kind::Heading: hui::ui::text(list, context_.fonts.semibold, l.text, T.x, base + 6.0f, size_ + 2.0f, k.accent); break;
			case Line::Kind::Gap: break;
			}
		}
		y += h;
	}
	list.pop_clip();
	// the text dissolves at the top and bottom edge
	const Color solid = k.card.with_alpha(0.97f), clear = k.card.with_alpha(0.0f);
	list.gradient_rect({T.x - 16.0f, T.y - 2.0f, T.w + 32.0f, 30.0f}, 0.0f, solid, clear);
	list.gradient_rect({T.x - 16.0f, T.y + T.h - 28.0f, T.w + 32.0f, 30.0f}, 0.0f, clear, solid);

	// the scroll bar
	const float total = content_height();
	if (total > T.h) {
		const Rect track{P.x + P.w - 52.0f, T.y, 8.0f, T.h};
		list.rounded_rect(track, 4.0f, k.line.with_alpha(0.6f));
		const float thumb = std::max(48.0f, track.h * T.h / total);
		const float u = max_scroll() > 0.0f ? std::clamp(scroll_.offset() / max_scroll(), 0.0f, 1.0f) : 0.0f;
		list.rounded_rect({track.x, track.y + (track.h - thumb) * u, track.w, thumb}, 4.0f, k.accent);
	}
	list.pop_transform();
	list.pop_opacity();
}

} // namespace dm::ui
