// Debrid Manager - the "Not enough space" question. See space_dialog.hpp.
//
// Layout (1920 x 1080 canvas): a 900 px glass panel, centred a little above the middle.
//   heading                      y +70
//   what it is about             y +122, one line
//   what is needed and free      the lines under it
//   "Choose a drive for it"      when a drive holds it; else the sentence that says how far off the roomiest one is
//   the rows                     the drives (name left, free space right), Choose a folder..., Cancel: 64 px apart
#include "space_dialog.hpp"

#include "theme.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <cmath>

namespace dm::ui {

using hui::audio::Cue;
using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::mix;
using hui::gfx::Rect;
using hui::ui::Button;
using hui::ui::Hint;
using hui::ui::Painter;
using namespace util;

namespace {

constexpr float kPanelW = 900.0f, kRowStride = 64.0f, kRowH = 60.0f;
constexpr float kLineH = 36.0f;

} // namespace

void SpaceDialog::open(const SpaceOffer &offer, const std::string &subject) {
	offer_ = offer;
	subject_ = subject;
	const float inner = kPanelW - 80.0f;
	body_lines_ = context_.fonts.regular.font->wrap(offer_.body, 26.0f, inner);
	none_lines_ = offer_.none.empty() ? std::vector<std::string>() : context_.fonts.regular.font->wrap(offer_.none, 26.0f, inner);
	// where each part starts, from the top of the panel: heading, what it is about, the sentences, then the rows
	float y = 122.0f;
	if (!subject_.empty())
		y += kLineH + 8.0f;
	y += kLineH * static_cast<float>(body_lines_.size()) + 8.0f;
	if (!offer_.choices.empty() && !offer_.drives_title.empty())
		y += kLineH + 4.0f;
	y += kLineH * static_cast<float>(none_lines_.size()) + (none_lines_.empty() ? 0.0f : 8.0f);
	rows_top_ = y - 12.0f;
	height_ = rows_top_ + kRowStride * static_cast<float>(rows()) + 28.0f;
	open_ = true;
	answer_ = Answer();
	focus_ = 0;   // the roomiest drive is chosen; with none, the folder picker comes first
	pill_.snap(row(focus_));
}

Rect SpaceDialog::panel() const { return {(kScreenW - kPanelW) / 2.0f, (kScreenH - height_) / 2.0f - 20.0f, kPanelW, height_}; }

Rect SpaceDialog::row(size_t i) const {
	const Rect r = panel();
	return {r.x + 24.0f, r.y + rows_top_ + kRowStride * static_cast<float>(i), r.w - 48.0f, kRowH};
}

std::string SpaceDialog::row_label(size_t i) const {
	if (i < offer_.choices.size())
		return offer_.choices[i].label;
	return i == offer_.choices.size() ? "Choose a folder..." : "Cancel";
}

void SpaceDialog::answer(Answer::Kind kind, size_t index) {
	answer_.kind = kind;
	answer_.index = index;
	open_ = false;
}

bool SpaceDialog::back() {
	answer(Answer::Kind::Cancel, 0);
	return true;
}

SpaceDialog::Answer SpaceDialog::take_answer() {
	const Answer a = answer_;
	answer_ = Answer();
	return a;
}

void SpaceDialog::update(const SectionFrame &f) {
	const bool reduced = context_.reduced_motion;
	amount_.step(open_, f.dt, reduced);
	if (open_ && f.focused) {
		using hui::Action;
		using hui::Direction;
		const hui::InputFrame &pad = f.pad;
		if (pad.nav == Direction::down && focus_ + 1 < rows()) {
			focus_++;
			f.feedback.play(Cue::focus);
		} else if (pad.nav == Direction::up && focus_ > 0) {
			focus_--;
			f.feedback.play(Cue::focus);
		}
		if (pad.is_pressed(Action::confirm)) {
			if (focus_ < offer_.choices.size()) {
				answer(Answer::Kind::Drive, focus_);
				f.feedback.play(Cue::launch);
			} else if (focus_ == offer_.choices.size()) {
				answer(Answer::Kind::Folder, 0);
				f.feedback.play(Cue::select);
			} else {
				answer(Answer::Kind::Cancel, 0);
				f.feedback.play(Cue::back);
			}
		}
	}
	if (open_) {
		focus_ = std::min(focus_, rows() - 1);
		pill_.target(row(focus_));
	}
	pill_.update(f.dt);
	if (reduced)
		pill_.snap(row(std::min(focus_, rows() - 1)));
	hints_.clear();
	if (open_) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
	}
}

void SpaceDialog::draw(const SectionDraw &d) const {
	if (!visible())
		return;
	const Tokens &k = tokens();
	const float a = util::shown(amount_);
	DrawList &list = d.overlay;
	veil(list, a);
	const Rect r = panel();
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, r);
	util::panel_content(list, a);   // the backing leads, the content follows

	const float x = r.x + 40.0f, inner = r.w - 80.0f;
	hui::ui::text(list, context_.fonts.display, offer_.heading, x, r.y + 70.0f, 36.0f, k.text);
	float y = r.y + 122.0f;
	if (!subject_.empty()) {
		hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, subject_, 28.0f, inner), x, y, 28.0f, k.text);
		y += kLineH + 8.0f;
	}
	for (const std::string &part : body_lines_) {
		hui::ui::text(list, context_.fonts.regular, part, x, y, 26.0f, k.muted);
		y += kLineH;
	}
	y += 8.0f;
	if (!offer_.choices.empty() && !offer_.drives_title.empty()) {
		hui::ui::text(list, context_.fonts.semibold, offer_.drives_title, x, y, 26.0f, k.text);
		y += kLineH + 4.0f;
	}
	for (const std::string &part : none_lines_) {
		hui::ui::text(list, context_.fonts.regular, part, x, y, 26.0f, k.text);
		y += kLineH;
	}

	// the rows, the chosen one under the accent pill
	const Rect p = pill_.value();
	list.shadow({p.x, p.y + 4.0f, p.w, p.h}, 16.0f, 16.0f, k.accent.with_alpha(0.25f));
	list.rounded_rect(p, 16.0f, k.accent);
	for (size_t i = 0; i < rows(); i++) {
		const Rect rr = row(i);
		const float under = smooth01(1.0f - std::fabs(p.cy() - rr.cy()) / 60.0f);
		const Color ink = mix(k.text, k.accent_text, under);
		hui::ui::text(list, context_.fonts.semibold, row_label(i), rr.x + 24.0f, baseline(rr.cy(), 28.0f), 28.0f, ink);
		if (i < offer_.choices.size())
			hui::ui::text(list, context_.fonts.regular, offer_.choices[i].detail, rr.x + rr.w - 24.0f, baseline(rr.cy(), 26.0f), 26.0f,
			              mix(k.muted, k.accent_text, under), Align::right);
	}
	list.pop_transform();
	list.pop_opacity();
}

} // namespace dm::ui
