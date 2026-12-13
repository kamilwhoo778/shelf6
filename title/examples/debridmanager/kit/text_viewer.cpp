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
constexpr float kNoteInset = 26.0f;   // from the band's left edge to its text
constexpr float kNotePad = 14.0f;     // the band's right padding

// "12. text" -> the number with its dot and the text; false when the line is not a numbered step
bool numbered(const std::string &raw, std::string &label, std::string &body) {
	size_t i = 0;
	while (i < raw.size() && i < 3 && raw[i] >= '0' && raw[i] <= '9')
		i++;
	if (i == 0 || i + 1 >= raw.size() || raw[i] != '.' || raw[i + 1] != ' ')
		return false;
	label = raw.substr(0, i + 1);
	body = raw.substr(i + 2);
	return !body.empty();
}

// A wrapped line whose one word is wider than `width` (a web address) is cut where it fits, after a "/", "." or "-" when there is one
// close enough, so it never runs past the panel
void break_wide(const hui::ui::FontRef &font, float size, float width, const std::string &line, std::vector<std::string> &out) {
	std::string rest = line;
	while (font.measure(rest, size) > width && rest.size() > 1) {
		size_t fit = 0, nice = 0;
		for (size_t i = 1; i <= rest.size(); i++) {
			if (i < rest.size() && (static_cast<unsigned char>(rest[i]) & 0xC0) == 0x80)
				continue;   // inside a UTF-8 sequence
			if (font.measure(rest.substr(0, i), size) > width)
				break;
			fit = i;
			const char last = rest[i - 1];
			if (last == '/' || last == '.' || last == '-' || last == ' ')
				nice = i;
		}
		if (fit == 0)
			fit = 1;   // not even one letter fits: take it anyway, or this never ends
		const size_t cut = nice > fit / 2 ? nice : fit;
		out.push_back(rest.substr(0, cut));
		rest.erase(0, cut);
	}
	out.push_back(rest);
}
} // namespace

Rect TextViewer::panel_rect() { return {(kScreenW - kPanelW) / 2.0f, 100.0f, kPanelW, kPanelH}; }
Rect TextViewer::text_rect() {
	const Rect p = panel_rect();
	return {p.x + 56.0f, p.y + 112.0f, p.w - 56.0f - 76.0f, p.h - 112.0f - 40.0f};
}

void TextViewer::open(const std::string &title, const std::vector<std::string> &lines, float size, bool guide) {
	open_ = true;
	title_ = title;
	size_ = std::max(24.0f, size);
	lines_.clear();
	const Rect T = text_rect();
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const auto wrap_to = [&](const std::string &body, float width) {
		std::vector<std::string> cut;
		for (const std::string &w : regular.font->wrap(body, size_, width))
			break_wide(regular, size_, width, w, cut);
		return cut;
	};
	for (const std::string &raw : lines) {
		if (raw.find_first_not_of(' ') == std::string::npos) {
			// a run of blank lines is one gap
			if (!lines_.empty() && lines_.back().kind != Line::Kind::Gap)
				lines_.push_back({Line::Kind::Gap, std::string(), true, std::string()});
			continue;
		}
		if (raw.size() > 4 && raw.compare(0, 3, "== ") == 0 && raw.compare(raw.size() - 3, 3, " ==") == 0) {
			lines_.push_back({Line::Kind::Heading, raw.substr(3, raw.size() - 6), true, std::string()});
			continue;
		}
		if (guide) {
			std::string label, body;
			if (numbered(raw, label, body)) {
				bool first = true;
				for (const std::string &w : wrap_to(body, T.w - kBulletIndent)) {
					lines_.push_back({Line::Kind::Step, w, first, first ? label : std::string()});
					first = false;
				}
				continue;
			}
			if (raw.size() > 2 && raw[0] == '>' && raw[1] == ' ') {
				// the band has room above and below its text; notes that follow each other share one band
				const bool joins = !lines_.empty() && lines_.back().kind == Line::Kind::NotePad;
				if (joins)
					lines_.pop_back();
				else
					lines_.push_back({Line::Kind::NotePad, std::string(), true, std::string()});
				bool first = true;
				for (const std::string &w : wrap_to(raw.substr(2), T.w - kNoteInset - kNotePad)) {
					lines_.push_back({Line::Kind::Note, w, first && !joins, std::string()});
					first = false;
				}
				lines_.push_back({Line::Kind::NotePad, std::string(), true, std::string()});
				continue;
			}
		}
		const bool bullet = raw.size() > 2 && (raw[0] == '-' || raw[0] == '*') && raw[1] == ' ';
		const std::string body = bullet ? raw.substr(2) : raw;
		// leading spaces are kept as a hanging indent no wider than the panel allows: licence texts are indented lists
		bool first = true;
		for (const std::string &w : wrap_to(body, T.w - (bullet ? kBulletIndent : 0.0f))) {
			lines_.push_back({bullet ? Line::Kind::Bullet : Line::Kind::Text, w, first, std::string()});
			first = false;
		}
	}
	scroll_.position.snap(0.0f);
	scroll_.position.target = 0.0f;
	hints_.clear();
	hints_.push_back({Button::dpad, "Scroll"});
	hints_.push_back({Button::l2, "Page", Button::r2});
}

float TextViewer::height_of(const Line &l) const {
	switch (l.kind) {
	case Line::Kind::Gap: return line_height() * 0.5f;
	case Line::Kind::Heading: return line_height() * 1.25f;
	case Line::Kind::NotePad: return line_height() * 0.3f;
	default: return line_height();
	}
}

float TextViewer::content_height() const {
	float h = 0.0f;
	for (const Line &l : lines_)
		h += height_of(l);
	return h;
}

float TextViewer::max_scroll() const { return std::max(0.0f, content_height() - text_rect().h + 8.0f); }

void TextViewer::update(const SectionFrame &f) {
	const bool reduced = context_.reduced_motion;
	amount_.step(open_, f.dt, reduced);   // debrid-manager: Polish P2 (core/motion.hpp)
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
	const float a = util::shown(amount_);
	DrawList &list = d.overlay;
	veil(list, a);
	const Rect P = panel_rect();
	util::push_panel(list, P, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, P, kGlassCover);
	util::panel_content(list, a);   // the backing leads, the content follows
	hui::ui::text(list, context_.fonts.display, title_, P.x + 56.0f, P.y + 74.0f, 36.0f, k.text);
	list.rounded_rect({P.x + 40.0f, P.y + 96.0f, P.w - 80.0f, 2.0f}, 1.0f, k.line.with_alpha(0.7f));

	const Rect T = text_rect();
	list.push_clip({T.x - 8.0f, T.y, T.w + 16.0f, T.h});
	float y = T.y - scroll_.offset();
	for (const Line &l : lines_) {
		const float h = height_of(l);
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
			case Line::Kind::Step:
				if (l.first)
					hui::ui::text(list, context_.fonts.semibold, l.label, T.x, base, size_, k.accent);
				hui::ui::text(list, context_.fonts.regular, l.text, T.x + kBulletIndent, base, size_, k.text);
				break;
			case Line::Kind::Note:
				// the lines of one note touch, so the tinted band reads as one block with its amber edge
				list.rounded_rect({T.x, y, T.w, h}, 0.0f, k.accent.with_alpha(0.10f));
				list.rounded_rect({T.x, y, 4.0f, h}, 0.0f, k.accent);
				hui::ui::text(list, context_.fonts.regular, l.text, T.x + kNoteInset, base, size_, k.text);
				break;
			case Line::Kind::NotePad:
				list.rounded_rect({T.x, y, T.w, h}, 0.0f, k.accent.with_alpha(0.10f));
				list.rounded_rect({T.x, y, 4.0f, h}, 0.0f, k.accent);
				break;
			case Line::Kind::Gap: break;
			}
		}
		y += h;
	}
	list.pop_clip();
	// the text dissolves at the top and bottom edge
	// (only where text goes on past the edge: at the top of the page the first line is not dimmed, nor the last at the bottom of one that fits)
	const float above = std::clamp(scroll_.offset() / 30.0f, 0.0f, 1.0f);
	const float below = std::clamp((max_scroll() - scroll_.offset()) / 30.0f, 0.0f, 1.0f);
	const Color clear = k.card.with_alpha(0.0f);
	if (above > 0.0f)
		list.gradient_rect({T.x - 16.0f, T.y - 2.0f, T.w + 32.0f, 30.0f}, 0.0f, k.card.with_alpha(0.97f * above), clear);
	if (below > 0.0f)
		list.gradient_rect({T.x - 16.0f, T.y + T.h - 28.0f, T.w + 32.0f, 30.0f}, 0.0f, clear, k.card.with_alpha(0.97f * below));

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
