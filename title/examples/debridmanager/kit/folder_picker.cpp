// Debrid Manager - the folder picker. See folder_picker.hpp. core/folder_browser.cpp does the browsing; this draws it and
// takes the pad.
//
// Layout (1920 x 1080 canvas): a 1200 x 830 glass panel at 360,100.
//   heading and free space      y +70
//   drive chips                 y +126
//   breadcrumbs                 y +190
//   list                        y +226 ... 484 px, rows 64 px, scrolled; dissolves at its edges
//   footer                      y +P.h - 56: the choose and new-folder pills
// The naming panel (New folder) slides up from the bottom over the lower half, with the kit's keyboard, as Downloads'
// password panel does.
#include "folder_picker.hpp"

#include "depth.hpp"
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
using hui::ui::Look;
using hui::ui::Painter;
using namespace util;

namespace {

constexpr float kPanelW = 1200.0f, kPanelH = 830.0f;

std::string leaf_of(const std::string &path) {
	std::string p = path;
	while (p.size() > 1 && p.back() == '/')
		p.pop_back();
	const size_t slash = p.rfind('/');
	return slash == std::string::npos ? p : p.substr(slash + 1);
}

void chevron(DrawList &l, float x, float cy, float half, Color c) {
	l.line(x - half * 0.5f, cy - half, x + half * 0.5f, cy, 2.5f, c);
	l.line(x + half * 0.5f, cy, x - half * 0.5f, cy + half, 2.5f, c);
}

} // namespace

Rect FolderPicker::panel_rect() { return {(kScreenW - kPanelW) / 2.0f, 100.0f, kPanelW, kPanelH}; }
Rect FolderPicker::list_rect() {
	const Rect p = panel_rect();
	return {p.x + 32.0f, p.y + 226.0f, p.w - 64.0f, p.h - 226.0f - 120.0f};
}
Rect FolderPicker::naming_rect() {
	const Rect p = panel_rect();
	return {p.x, p.y + p.h - 534.0f, p.w, 534.0f};
}

FolderPicker::FolderPicker(SectionContext &context) : context_(context), browser_(context.results) {
	keys_.style.theme = keyboard_theme(context_.theme);
	keys_.style.bindings = hui::ui::KeyboardBindings::standard();
	keys_.style.panel = false;
	keys_.style.max_length = 64;
	keys_.style.entrance_step = 0.0f;
	const Rect n = naming_rect();
	keys_.set_bounds({n.cx() - 520.0f, n.y + 160.0f, 1040.0f, 364.0f});
	keys_.on_text = [this](std::string_view s) { name_ += std::string(s); };
	keys_.on_backspace = [this] { pop_character(name_); };
}

void FolderPicker::open(const std::string &start, const std::string &heading) {
	heading_ = heading;
	open_ = true;
	naming_ = false;
	naming_amount_ = 0.0f;
	name_.clear();
	chosen_.clear();
	chosen_ready_ = false;
	zone_ = Zone::List;
	row_ = 0;
	rows_.clear();
	came_from_.clear();
	seen_version_ = browser_.version();
	depth_.resize(0);
	scroll_.position.snap(0.0f);
	browser_.open(start);
	seen_version_ = ~browser_.version();   // the first listing rebuilds the rows
	rows_.clear();
	build_hints();
}

bool FolderPicker::take_chosen(std::string &out) {
	if (!chosen_ready_)
		return false;
	chosen_ready_ = false;
	out = chosen_;
	return true;
}

bool FolderPicker::back() {
	if (naming_) {
		naming_ = false;
		std::fill(name_.begin(), name_.end(), '\0');
		name_.clear();
		return true;
	}
	close();   // the shell plays the back sound for ○
	return true;
}

void FolderPicker::close() {
	chosen_ready_ = false;
	open_ = false;
	naming_ = false;
	name_.clear();
	browser_.close();
}

void FolderPicker::start_naming(hui::ui::Feedback &fb) {
	naming_ = true;
	name_.clear();
	keys_.enter();
	keys_.set_focus(2, 0, true);
	fb.play(Cue::modal_open);
}

int FolderPicker::focusable_rows() const {
	int n = 0;
	for (const Row &r : rows_)
		if (r.kind != Row::Kind::File)
			n++;
	return n;
}

void FolderPicker::rebuild_rows() {
	const DirListing &l = browser_.listing();
	rows_.clear();
	if (browser_.can_go_up())
		rows_.push_back({Row::Kind::Up, leaf_of(l.parent), 0});
	for (const std::string &d : l.dirs)
		rows_.push_back({Row::Kind::Folder, d, 0});
	for (const DirFile &f : l.files)
		rows_.push_back({Row::Kind::File, f.name, f.size});
	depth_.resize(row_count());
	// where the focus lands: the folder just left, else the first sub folder, else "Up"
	row_ = 0;
	bool found = false;
	if (!came_from_.empty()) {
		for (int i = 0; i < row_count(); i++)
			if (rows_[static_cast<size_t>(i)].kind == Row::Kind::Folder && rows_[static_cast<size_t>(i)].name == came_from_) {
				row_ = i;
				found = true;
				break;
			}
	}
	if (!found) {
		for (int i = 0; i < row_count(); i++)
			if (rows_[static_cast<size_t>(i)].kind == Row::Kind::Folder) {
				row_ = i;
				found = true;
				break;
			}
	}
	came_from_.clear();
	zone_ = Zone::List;
	scroll_.position.snap(0.0f);
}

std::vector<FolderPicker::CrumbBox> FolderPicker::crumb_boxes(bool *cut) const {
	const DirListing &l = browser_.listing();
	const std::vector<Crumb> all = breadcrumbs(l.path, browser_.roots());
	const Rect L = list_rect();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float pad = 16.0f, sep = 34.0f, ellipsis = 44.0f, h = 48.0f;
	// from the folder being looked at backwards, as many as fit
	std::vector<float> widths(all.size());
	for (size_t i = 0; i < all.size(); i++)
		widths[i] = std::min(font.measure(all[i].label, 24.0f) + 2.0f * pad, 300.0f);
	float used = 0.0f;
	size_t first = all.size();
	for (size_t i = all.size(); i-- > 0;) {
		const float next = used + widths[i] + (first < all.size() ? sep : 0.0f);
		const float reserve = i > 0 ? ellipsis : 0.0f;
		if (next + reserve > L.w && first < all.size())
			break;
		used = next;
		first = i;
	}
	if (cut)
		*cut = first > 0 && !all.empty();
	std::vector<CrumbBox> out;
	float x = L.x + (first > 0 ? ellipsis : 0.0f);
	for (size_t i = first; i < all.size(); i++) {
		out.push_back({all[i], {x, panel_rect().y + 190.0f - h / 2.0f, widths[i], h}});
		x += widths[i] + sep;
	}
	return out;
}

void FolderPicker::update(const SectionFrame &f) {
	const bool reduced = context_.reduced_motion;
	const float tau = reduced ? 0.0f : 0.07f;
	const auto approach = [&](float &value, bool on) { value = tau <= 0.0f ? (on ? 1.0f : 0.0f) : ease_toward(value, on ? 1.0f : 0.0f, f.dt, tau); };
	approach(amount_, open_);
	approach(naming_amount_, open_ && naming_);

	if (open_) {
		if (browser_.version() != seen_version_) {
			seen_version_ = browser_.version();
			rebuild_rows();
		}
		if (f.focused) {
			if (naming_)
				input_naming(f);
			else
				input_main(f);
		}
	}
	if (open_ || naming_amount_ > 0.02f) {
		keys_.style.reduced_motion = reduced;
		keys_.set_length(character_count(name_));
		keys_.set_active(naming_);
		keys_.update(f.dt);
	}
	depth_.focus(open_ && !naming_ && zone_ == Zone::List && row_focusable(row_) ? row_ : -1);
	depth_.update(f.dt, reduced);
	if (row_count() > 0 && row_focusable(row_)) {
		const Rect L = list_rect();
		const float content = row_top(row_count() - 1) + kRowH + 12.0f;
		scroll_.reveal(row_top(row_), row_top(row_) + kRowH, L.h, 40.0f, content);
	}
	scroll_.update(f.dt);
	build_hints();
}

void FolderPicker::input_naming(const SectionFrame &f) {
	const hui::ui::Event ev = keys_.handle(f.pad, f.feedback);
	if (ev == hui::ui::Event::activated) {
		// Done: an empty or unusable name asks again, as the web page does
		const std::string clean = clean_folder_name(name_);
		if (clean.empty()) {
			f.feedback.play(Cue::error);
			return;
		}
		browser_.make_folder(clean);
		naming_ = false;
		name_.clear();
		f.feedback.play(Cue::select);
	}
}

void FolderPicker::input_main(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	const std::vector<std::string> &roots = browser_.roots();
	const int drives = static_cast<int>(roots.size());
	const std::vector<CrumbBox> crumbs = crumb_boxes();
	const int crumb_count = static_cast<int>(crumbs.size());
	const auto moved = [&] { f.feedback.play(Cue::focus); };

	// the current drive: where the focus starts on the chips
	const auto current_drive = [&] {
		int best = 0;
		size_t len = 0;
		for (int i = 0; i < drives; i++) {
			const std::string &r = roots[static_cast<size_t>(i)];
			const std::string &p = browser_.path();
			if (p.compare(0, r.size(), r) == 0 && r.size() >= len) {
				best = i;
				len = r.size();
			}
		}
		return best;
	};

	switch (zone_) {
	case Zone::Drives:
		if (pad.nav == Direction::left && drive_ > 0) {
			drive_--;
			moved();
		} else if (pad.nav == Direction::right && drive_ + 1 < drives) {
			drive_++;
			moved();
		} else if (pad.nav == Direction::down) {
			zone_ = crumb_count > 0 ? Zone::Path : Zone::List;
			crumb_ = std::max(0, crumb_count - 1);
			moved();
		}
		if (pad.is_pressed(Action::confirm) && drive_ < drives) {
			browser_.go(roots[static_cast<size_t>(drive_)]);
			f.feedback.play(Cue::select);
		}
		break;
	case Zone::Path:
		if (pad.nav == Direction::left && crumb_ > 0) {
			crumb_--;
			moved();
		} else if (pad.nav == Direction::right && crumb_ + 1 < crumb_count) {
			crumb_++;
			moved();
		} else if (pad.nav == Direction::up && drives > 0) {
			zone_ = Zone::Drives;
			drive_ = current_drive();
			moved();
		} else if (pad.nav == Direction::down && row_count() > 0) {
			zone_ = Zone::List;
			moved();
		}
		if (pad.is_pressed(Action::confirm) && crumb_ >= 0 && crumb_ < crumb_count) {
			browser_.go(crumbs[static_cast<size_t>(crumb_)].crumb.path);
			f.feedback.play(Cue::select);
		}
		break;
	case Zone::List:
		if (pad.nav == Direction::up) {
			int i = row_ - 1;
			while (i >= 0 && !row_focusable(i))
				i--;
			if (i >= 0) {
				row_ = i;
				moved();
			} else if (crumb_count > 0) {
				zone_ = Zone::Path;
				crumb_ = crumb_count - 1;
				moved();
			} else if (drives > 0) {
				zone_ = Zone::Drives;
				drive_ = current_drive();
				moved();
			}
		} else if (pad.nav == Direction::down) {
			int i = row_ + 1;
			while (i < row_count() && !row_focusable(i))
				i++;
			if (i < row_count()) {
				row_ = i;
				moved();
			}
		}
		if (pad.is_pressed(Action::confirm) && row_focusable(row_) && !browser_.loading()) {
			const Row &row = rows_[static_cast<size_t>(row_)];
			if (row.kind == Row::Kind::Up) {
				came_from_ = leaf_of(browser_.path());
				browser_.up();
			} else {
				browser_.enter(row.name);
			}
			f.feedback.play(Cue::select);
		}
		break;
	}

	if (pad.is_pressed(Action::north)) {
		// this folder, as long as it is the one on screen
		if (browser_.listing().ok && !browser_.loading()) {
			chosen_ = browser_.path();
			chosen_ready_ = true;
			open_ = false;
			browser_.close();
			f.feedback.play(Cue::select);
		} else {
			f.feedback.play(Cue::error);
		}
	} else if (pad.is_pressed(Action::west)) {
		if (browser_.listing().ok && !browser_.loading())
			start_naming(f.feedback);
		else
			f.feedback.play(Cue::error);
	}
}

void FolderPicker::build_hints() {
	hints_.clear();
	if (naming_) {
		hints_.push_back({Button::cross, "Type"});
		hints_.push_back({Button::square, "Delete"});
		hints_.push_back({Button::triangle, "Space"});
		hints_.push_back({Button::l2, "Shift / Symbols", Button::r2});
		return;
	}
	const char *open = "Open";
	switch (zone_) {
	case Zone::Drives: open = "Show drive"; break;
	case Zone::Path: open = "Go there"; break;
	case Zone::List:
		open = row_focusable(row_) && rows_[static_cast<size_t>(row_)].kind == Row::Kind::Up ? "Go up" : "Open";
		break;
	}
	if (zone_ != Zone::List || row_focusable(row_))
		hints_.push_back({Button::cross, open});
	hints_.push_back({Button::triangle, "Choose this folder"});
	hints_.push_back({Button::square, "New folder"});
}

// ---------- drawing ----------

void FolderPicker::draw_row(DrawList &list, const Row &row, int index, const Rect &r) const {
	const Tokens &k = tokens();
	const bool file = row.kind == Row::Kind::File;
	DepthScope scope(list, r, depth_, index);
	Painter paint(list, context_.fonts, context_.glass_theme);
	const float f = depth_.focused() == index ? std::clamp((depth_.scale(index) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
	if (!file) {
		list.rounded_rect(r, 16.0f, scope.tint(mix(k.raised.with_alpha(0.55f), k.raised, f)));
		paint.focus_ring(r, 16.0f, f);
	}
	const float cy = r.cy();
	const float gx = r.x + 40.0f;
	if (row.kind == Row::Kind::Up) {
		const Color c = scope.tint(mix(k.muted, k.accent, f));
		list.line(gx - 11.0f, cy + 5.0f, gx, cy - 7.0f, 3.0f, c);
		list.line(gx, cy - 7.0f, gx + 11.0f, cy + 5.0f, 3.0f, c);
		hui::ui::text(list, context_.fonts.semibold, "Up one level", r.x + 80.0f, baseline(cy, 28.0f), 28.0f, scope.tint(k.text));
		if (!row.name.empty())
			hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, row.name, 26.0f, 360.0f), r.x + r.w - 28.0f, baseline(cy, 26.0f), 26.0f,
			              scope.tint(k.muted), Align::right);
	} else if (row.kind == Row::Kind::Folder) {
		draw_folder_glyph(list, gx, cy, scope.tint(mix(k.muted, k.accent, 0.35f + 0.65f * f)));
		hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, row.name, 28.0f, r.w - 80.0f - 70.0f), r.x + 80.0f, baseline(cy, 28.0f), 28.0f,
		              scope.tint(k.text));
		chevron(list, r.x + r.w - 34.0f, cy, 9.0f, scope.tint(mix(k.control, k.accent, f)));
	} else {
		// a file: listed so the folder's contents are clear, and not something to open
		const Color c = k.muted.with_alpha(0.55f);
		list.bordered_rect({gx - 13.0f, cy - 17.0f, 26.0f, 34.0f}, 5.0f, c.with_alpha(0.12f), 2.0f, c);
		hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, row.name, 26.0f, r.w - 80.0f - 200.0f), r.x + 80.0f, baseline(cy, 26.0f), 26.0f, c);
		hui::ui::text(list, context_.fonts.regular, format_bytes(row.size), r.x + r.w - 28.0f, baseline(cy, 26.0f), 26.0f, c, Align::right);
	}
}

void FolderPicker::draw(const SectionDraw &d) const {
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

	const DirListing &l = browser_.listing();
	const float x0 = P.x + 40.0f;
	hui::ui::text(list, context_.fonts.display, heading_, x0, P.y + 70.0f, 36.0f, k.text);
	const std::string free = format_free(l.free);
	if (!free.empty())
		hui::ui::text(list, context_.fonts.semibold, free, P.x + P.w - 40.0f, P.y + 68.0f, 26.0f, k.muted, Align::right);

	// the drives
	const std::vector<std::string> &roots = browser_.roots();
	{
		float x = P.x + 32.0f;
		const float cy = P.y + 126.0f;
		int current = -1;
		size_t len = 0;
		for (size_t i = 0; i < roots.size(); i++)
			if (l.path.compare(0, roots[i].size(), roots[i]) == 0 && roots[i].size() >= len) {
				current = static_cast<int>(i);
				len = roots[i].size();
			}
		for (size_t i = 0; i < roots.size(); i++) {
			const std::string label = root_label(roots[i]);
			const float w = context_.fonts.semibold.measure(label, 24.0f) + 48.0f;
			const Rect c{x, cy - 26.0f, w, 52.0f};
			const bool on = static_cast<int>(i) == current;
			if (on)
				list.rounded_rect(c, 26.0f, k.accent);
			else
				list.bordered_rect(c, 26.0f, k.raised.with_alpha(0.8f), 1.5f, k.line);
			hui::ui::text(list, context_.fonts.semibold, label, c.cx(), baseline(cy, 24.0f), 24.0f, on ? k.accent_text : k.text, Align::center);
			paint.focus_ring(c, 26.0f, open_ && !naming_ && zone_ == Zone::Drives && drive_ == static_cast<int>(i) ? 1.0f : 0.0f);
			x += w + 12.0f;
		}
	}

	// the path
	{
		bool cut = false;
		const std::vector<CrumbBox> boxes = crumb_boxes(&cut);
		const float cy = P.y + 190.0f;
		const Rect L = list_rect();
		if (cut)
			hui::ui::text(list, context_.fonts.semibold, "...", L.x + 6.0f, baseline(cy, 24.0f), 24.0f, k.muted);
		for (size_t i = 0; i < boxes.size(); i++) {
			const CrumbBox &b = boxes[i];
			const bool last = i + 1 == boxes.size();
			const bool focus = open_ && !naming_ && zone_ == Zone::Path && crumb_ == static_cast<int>(i);
			if (last)
				list.rounded_rect(b.rect, 24.0f, k.raised);
			hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, b.crumb.label, 24.0f, b.rect.w - 32.0f), b.rect.cx(), baseline(cy, 24.0f), 24.0f,
			              last ? k.accent : k.muted, Align::center);
			paint.focus_ring(b.rect, 24.0f, focus ? 1.0f : 0.0f);
			if (!last)
				chevron(list, b.rect.x + b.rect.w + 17.0f, cy, 8.0f, k.control);
		}
	}

	// the list
	{
		const Rect L = list_rect();
		list.push_clip(L);
		if (rows_.empty()) {
			std::string message;
			Color tone = k.muted;
			if (browser_.loading() && !l.ok)
				message = "Opening the folder...";
			else if (!browser_.message().empty()) {
				message = browser_.message();
				tone = k.danger;
			} else if (l.ok)
				message = "This folder has no sub folders. Choose it, or make a new one with the square button.";
			if (!message.empty())
				hui::ui::paragraph(list, context_.fonts.regular, message, L.cx(), L.y + 150.0f, 28.0f, L.w - 160.0f, 40.0f, tone, 3, Align::center);
		} else {
			for (int i = 0; i < row_count(); i++) {
				const Rect r{L.x + 14.0f, L.y + row_top(i) - scroll_.offset(), L.w - 28.0f, kRowH};
				if (r.y + r.h < L.y - 20.0f || r.y > L.y + L.h + 20.0f)
					continue;
				draw_row(list, rows_[static_cast<size_t>(i)], i, r);
			}
			if (!browser_.message().empty()) {
				const Rect m{L.x, L.y + L.h - 56.0f, L.w, 48.0f};
				list.rounded_rect(m, 14.0f, k.card.with_alpha(0.96f));
				hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, browser_.message(), 24.0f, m.w - 40.0f), m.x + 20.0f, baseline(m.cy(), 24.0f), 24.0f,
				              k.danger);
			}
		}
		list.pop_clip();
		// the list dissolves at its edges
		const Color solid = k.card.with_alpha(0.97f), clear = k.card.with_alpha(0.0f);
		list.gradient_rect({L.x - 8.0f, L.y - 2.0f, L.w + 16.0f, 34.0f}, 0.0f, solid, clear);
		list.gradient_rect({L.x - 8.0f, L.y + L.h - 32.0f, L.w + 16.0f, 34.0f}, 0.0f, clear, solid);
	}

	// the footer: what the buttons do
	{
		const float cy = P.y + P.h - 56.0f;
		list.rounded_rect({P.x + 32.0f, cy - 52.0f, P.w - 64.0f, 2.0f}, 1.0f, k.line.with_alpha(0.7f));
		const hui::ui::FontRef &font = context_.fonts.semibold;
		hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
		float x = P.x + 40.0f;
		const auto pill = [&](Button glyph, const char *text, bool primary, bool active) {
			const float gw = hui::ui::button_width(glyph, 34.0f);
			const float w = 20.0f + gw + 12.0f + font.measure(text, 24.0f) + 24.0f;
			const Rect r{x, cy - 26.0f, w, 52.0f};
			const float alpha = active ? 1.0f : 0.45f;
			list.bordered_rect(r, 26.0f, primary ? k.accent.with_alpha(0.14f * alpha) : k.raised.with_alpha(0.9f * alpha), 1.5f, primary ? k.accent.with_alpha(alpha) : k.line);
			hui::ui::draw_button(list, context_.fonts, style, glyph, r.x + 20.0f, cy, 34.0f);
			hui::ui::text(list, font, text, r.x + 20.0f + gw + 12.0f, baseline(cy, 24.0f), 24.0f, (primary ? k.accent : k.text).with_alpha(alpha));
			x += w + 14.0f;
		};
		const bool ready = l.ok && !browser_.loading();
		pill(Button::triangle, "Choose this folder", true, ready);
		pill(Button::square, "New folder", false, ready);
		hui::ui::draw_button(list, context_.fonts, style, Button::circle, P.x + P.w - 40.0f - 34.0f - 12.0f - font.measure("Cancel", 24.0f) + 2.0f, cy, 34.0f);
		hui::ui::text(list, font, "Cancel", P.x + P.w - 40.0f, baseline(cy, 24.0f), 24.0f, k.muted, Align::right);
	}
	list.pop_transform();
	list.pop_opacity();

	if (naming_amount_ > 0.005f)
		draw_naming(d);
}

void FolderPicker::draw_naming(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = smooth01(naming_amount_);
	DrawList &list = d.overlay;
	const Rect N = naming_rect();
	list.push_opacity(a);
	list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - a) * (N.h + 40.0f));
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, N, 1.0f);
	hui::ui::text(list, context_.fonts.semibold, "New folder", N.x + 40.0f, N.y + 50.0f, 28.0f, k.text);
	hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, "Inside " + browser_.path(), 24.0f, N.w - 80.0f), N.x + 40.0f, N.y + 84.0f, 24.0f,
	              k.muted);
	const Rect field{N.x + 40.0f, N.y + 96.0f, N.w - 80.0f, 56.0f};
	const bool caret = std::fmod(d.time, 1.0f) < 0.6f && naming_;
	paint.field(field, std::string(), false, Look{1.0f, 0.0f, false});
	float tx = field.x + 22.0f;
	if (!name_.empty())
		tx += hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, name_, 26.0f, field.w - 60.0f), tx, baseline(field.cy(), 26.0f), 26.0f, k.text);
	else if (!caret)
		hui::ui::text(list, context_.fonts.regular, "Type a name", tx, baseline(field.cy(), 26.0f), 26.0f, k.muted);
	if (caret)
		list.rounded_rect({tx + 2.0f, field.cy() - 14.0f, 2.5f, 28.0f}, 1.0f, k.accent);
	hui::ui::Canvas canvas{list, context_.fonts, d.glass_texture, d.time};
	keys_.draw(canvas);
	list.pop_transform();
	list.pop_opacity();
}

} // namespace dm::ui
