// Debrid Manager - the provider library screens. See library_section.hpp for what they do; core/library.hpp and
// core/library_hub.hpp hold what they know. This file draws and takes the pad.
//
// Layout (the content area is 1368 x 790 at 456,142):
//   header      title and status line on the left, the Search and Sort pills on the right
//   banners     one line for each source that failed (at most two)
//   grid        two columns of 672 x 148 cards, scrolled by a Scroller; the focused card lifts (FocusDepth). The whole cloud comes
//               by itself, page after page (LibraryHub), so a grid may hold thousands of cards: only the rows on screen and a margin are
//               laid out and drawn (core/grid_nav.hpp). A footer that does not take the focus says that pages are still coming.
//   details     a 780 px glass panel from the right edge: title, Download all, the files
//   confirm     a centred glass dialog naming the files and the destination
//   sort        a small glass menu under the Sort pill
//   search      a glass panel along the bottom with the kit's on-screen keyboard
#include "library_section.hpp"

#include "../core/accounts.hpp"
#include "../core/grid_nav.hpp"
#include "core/held_step.hpp"
#include "depth.hpp"
#include "icons.hpp"
#include "item_panel.hpp"
#include "theme.hpp"
#include "light_draw.hpp"
#include "ui_util.hpp"
#include "ui/components/keyboard.hpp"
#include "ui/components/skeleton.hpp"
#include "ui/motion.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace dm::ui {

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::mix;
using hui::gfx::Rect;
using hui::audio::Cue;
using hui::ui::Button;
using hui::ui::ButtonKind;
using hui::ui::Hint;
using hui::ui::Look;
using hui::ui::Painter;
using util::glass_panel;

namespace {

constexpr float kCardW = 648.0f, kCardH = 148.0f, kGapX = 24.0f, kGapY = 20.0f;
constexpr float kHeaderH = 88.0f;
constexpr float kFadeH = 48.0f;   // the grid dissolves over this much at its top and bottom edge
constexpr float kBannerH = 44.0f;
constexpr int kSkeletonCards = 6;
constexpr float kFooterH = 72.0f;   // the line after the last row while pages are still coming
const GridMetrics kGridMetrics{2, kCardH, kGapY};
constexpr float kScreenW = hui::gfx::kVirtualWidth, kScreenH = hui::gfx::kVirtualHeight;
// App::content_rect(): sections draw into SectionDraw::area, but update() is not handed it
constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};


float baseline(float cy, float size) { return cy + size * 0.36f; }

constexpr float kUnderFade = 0.82f;   // debrid-manager: Task 8: how far the section dims behind the folder picker's glass (ui_util.hpp)

float smooth01(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}


// A string cut to fit, with an ellipsis
std::string fitted(const hui::ui::FontRef &font, const std::string &text, float size, float width) { return font.font->fit(text, size, width); }

// Utf-8: drop the last character
void pop_character(std::string &s) {
	if (s.empty())
		return;
	size_t i = s.size() - 1;
	while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80)
		i--;
	s.erase(i);
}

int character_count(const std::string &s) {
	int n = 0;
	for (unsigned char c : s)
		if ((c & 0xC0) != 0x80)
			n++;
	return n;
}


// debrid-manager: Task 7. keyboard_theme() moved to theme.hpp: the password dialog of Downloads uses it too.

// debrid-manager: Polish P3. The one glass_panel lives in ui_util.hpp (kit/ui_util.hpp)
enum class Glyph { Folder, File, Package };

void draw_glyph(DrawList &l, Glyph g, float cx, float cy, Color c) {
	switch (g) {
	case Glyph::Folder:
		l.rounded_rect({cx - 24.0f, cy - 14.0f, 48.0f, 34.0f}, 7.0f, c);
		l.rounded_rect({cx - 24.0f, cy - 22.0f, 24.0f, 12.0f}, 5.0f, c);
		break;
	case Glyph::File: util::draw_file_glyph(l, cx, cy, c); break;
	case Glyph::Package:
		l.bordered_rect({cx - 23.0f, cy - 20.0f, 46.0f, 40.0f}, 7.0f, c.with_alpha(0.16f), 2.5f, c);
		l.line(cx - 23.0f, cy - 6.0f, cx + 23.0f, cy - 6.0f, 2.5f, c);
		l.line(cx, cy - 20.0f, cx, cy - 6.0f, 2.5f, c);
		break;
	}
}

Glyph glyph_of(const lib::Entry &e) {
	const lib::Capabilities cap = lib::capabilities(e);
	if (cap.multiple)
		return Glyph::Folder;
	return cap.single_pkg ? Glyph::Package : Glyph::File;
}

// What the grid, or the card in its place, is showing
enum class Mode { Loading, SignedOut, Refused, Error, Empty, Grid };

// What the one button of a state card does
enum class Primary { None, SignIn, Retry, ClearSearch, Refresh };

} // namespace

class LibrarySection final : public Section {
public:
	LibrarySection(SectionContext &context, SectionId id, std::shared_ptr<LibraryShared> shared)
	    : context_(context), id_(id), shared_(std::move(shared)), panel_(context, shared_->hub) {
		lib::provider_of(id, provider_);
		for (hui::ui::Skeleton &s : skeleton_) {
			s.style.theme = context_.theme;
			s.style.kind = hui::ui::SkeletonKind::list_row;
			s.style.rows = 1;
			s.style.row_height = 84.0f;
		}
		keys_.style.theme = keyboard_theme(context_.theme);
		keys_.style.bindings = hui::ui::KeyboardBindings::standard();
		keys_.style.panel = false;
		keys_.style.exits.up = true;
		keys_.style.max_length = 64;
		keys_.style.entrance_step = 0.0f;
		keys_.set_bounds({search_panel().cx() - 520.0f, search_panel().y + 104.0f, 1040.0f, 364.0f});
		keys_.on_text = [this](std::string_view s) {
			shared_->query += std::string(s);
			reset_focus();
		};
		keys_.on_backspace = [this] {
			pop_character(shared_->query);
			reset_focus();
		};
	}

	SectionId id() const override { return id_; }

	void enter() override {
		shared_->all = false;
		close_layers();
		reset_focus();
		// debrid-manager: Task 8. This is the provider the title opens on next time; Settings may have changed the date format
		shared_->prefs.provider = id_;
		hub().reload_settings();
		was_focused_ = false;
	}
	void leave() override {
		close_layers();
		hub().left();   // the next library shown counts as selected: its list is looked at again if it is old
	}

	bool focusable() const override { return connected_ && status_known_ && (signed_in_ || shared_->hub.sign_in_available(provider_)); }
	bool dialog_open() const override {
		return sort_open_ || search_open_ || sort_amount_ > 0.02f || search_amount_ > 0.02f || panel_.visible();
	}
	bool wants_rail() const override { return want_rail_; }
	std::span<const Hint> hints(bool) const override { return hints_; }
	Rect focus_rect() const override { return focus_rect_; }

	bool back() override {
		if (panel_.is_open())
			return panel_.back();
		if (sort_open_) {
			sort_open_ = false;
			return true;
		}
		if (search_open_) {
			search_open_ = false;
			finish_search();
			return true;
		}
		return dialog_open();
	}

	void watch(const Snapshot &snapshot) override { hub().update(snapshot); }   // signed out in Settings: its list goes at once
	void update(const SectionFrame &f) override;
	void draw(const SectionDraw &d) const override;

	// The OPTIONS menu: a long library needs a way back to the top, and Refresh (it asks the whole cloud again, so it is not on a
	// trigger that is pulled by accident)
	std::vector<std::string> menu_actions() const override {
		if (!status_known_ || !signed_in_)
			return {};
		return {"Go to top", "Refresh library"};
	}
	void run_menu_action(int index, hui::ui::Feedback &fb) override {
		if (index == 0) {
			go_to_top();
		} else if (index == 1) {
			refresh();
		}
		(void)fb;
	}

	// Triangle and Square from the rail: Search and Sort, as the buttons do in the grid, for a signed-in library the service answers for
	RailFacts rail_facts() const override {
		RailFacts facts;
		facts.library_ready = connected_ && sort_and_search_on(mode_) && !dialog_open();
		return facts;
	}
	RailResult run_rail_action(RailAction action, hui::ui::Feedback &fb) override {
		if (!rail_facts().library_ready)
			return RailResult::None;
		switch (action) {
		case RailAction::Search: open_search(fb); return RailResult::NeedsFocus;
		case RailAction::Sort: open_sort(fb); return RailResult::NeedsFocus;
		default: return RailResult::None;
		}
	}

private:
	using Listing = LibraryHub::Listing;

	LibraryHub &hub() const { return shared_->hub; }
	const Listing &listing() const { return hub().listing(provider_, shared_->all, shared_->query, shared_->sort, shared_->quick); }

	// ---- state ----
	Mode mode(const Listing &l) const {
		if (!status_known_)
			return Mode::Loading;
		if (!signed_in_)
			return Mode::SignedOut;
		if (hub().refused(provider_) && !shared_->all)
			return Mode::Refused;
		if (!l.rows.empty())
			return Mode::Grid;
		// pages are still coming: nothing here yet is not nothing at all (no button: it fills by itself)
		if (l.fetching)
			return Mode::Loading;
		if (!l.failures.empty() && l.loaded == 0)
			return Mode::Error;
		return Mode::Empty;
	}
	Primary primary_of(Mode m, const Listing &l) const {
		switch (m) {
		case Mode::SignedOut:
		case Mode::Refused: return hub().sign_in_available(provider_) ? Primary::SignIn : Primary::None;
		case Mode::Error: return Primary::Retry;
		case Mode::Empty: return filtering() ? Primary::ClearSearch : Primary::Refresh;
		default: return Primary::None;
		}
	}
	bool bar_usable(Mode m) const { return m == Mode::Grid || m == Mode::Empty || (m == Mode::Loading && signed_in_); }
	// Sort and Search are there in every state but the signed-out card and the first load before the sign-in is known
	bool sort_and_search_on(Mode m) const { return !(m == Mode::SignedOut || m == Mode::Refused || (m == Mode::Loading && !signed_in_)); }
	bool filtering() const { return !shared_->query.empty() || shared_->quick.any(); }
	const char *primary_label(Primary p) const {
		switch (p) {
		case Primary::SignIn: return "Open Accounts";
		case Primary::Retry: return "Try again";
		case Primary::ClearSearch: return shared_->query.empty() ? "Clear filters" : shared_->quick.any() ? "Clear search and filters" : "Clear search";
		case Primary::Refresh: return "Refresh";
		default: return "";
		}
	}
	void run_primary(Primary p, hui::ui::Feedback &fb) {
		switch (p) {
		case Primary::SignIn: context_.navigation.open_accounts(id_); break;
		case Primary::Retry:
		case Primary::Refresh: refresh(); break;
		case Primary::ClearSearch:
			shared_->query.clear();
			shared_->quick = lib::QuickSet{};
			reset_focus();
			break;
		case Primary::None: return;
		}
		fb.play(Cue::select);
	}
	void refresh() {
		if (shared_->all) {
			for (int i = 0; i < lib::kProviderCount; i++)
				if (hub().signed_in(static_cast<lib::Provider>(i)))
					hub().refresh(static_cast<lib::Provider>(i));
		} else {
			hub().refresh(provider_);
		}
		context_.toasts.push(std::string("Refreshing ") + (shared_->all ? "all providers" : lib::provider_title(provider_)) + "...", ToastKind::Info, 2.5f);
	}

	void reset_focus() {
		cell_ = 0;
		focus_key_.clear();
		scroll_.position.target = 0.0f;
		grid_reset_ = true;
	}
	// OPTIONS > Go to top: the first card, with no long glide up through thousands of rows
	void go_to_top() {
		reset_focus();
		scroll_.position.snap(0.0f);
		bar_ = -1;
	}
	void close_layers() {
		panel_.close();
		sort_open_ = search_open_ = false;
		sort_amount_ = search_amount_ = 0.0f;
	}

	// ---- geometry ----
	static Rect search_panel() { return {kArea.x, kArea.y + kArea.h + 14.0f - 488.0f, kArea.w, 488.0f}; }
	static Rect sort_panel() { return {kArea.x + kArea.w - 460.0f, kArea.y + 96.0f, 460.0f, 32.0f + static_cast<float>(lib::kSortCount) * 64.0f}; }
	static Rect sort_row(int i) {
		const Rect r = sort_panel();
		return {r.x + 16.0f, r.y + 16.0f + static_cast<float>(i) * 64.0f, r.w - 32.0f, 64.0f};
	}
	float banner_height(const Listing &l, Mode m) const {
		if (m == Mode::Error || m == Mode::SignedOut || m == Mode::Refused)
			return 0.0f;
		const int n = banner_lines(l);
		return n == 0 ? 0.0f : static_cast<float>(n) * (kBannerH + 8.0f);
	}
	static int banner_lines(const Listing &l) {
		const int shown = static_cast<int>(std::min<size_t>(l.failures.size(), 2));
		return shown + (l.failures.size() > 2 ? 1 : 0);
	}
	float grid_top(const Listing &l, Mode m) const { return kArea.y + kHeaderH + banner_height(l, m); }
	static Rect cell_rect(float top, int i, float scroll) {
		const int col = i % 2, row = i / 2;
		return {kArea.x + (kArea.w - 2.0f * kCardW - kGapX) / 2.0f + static_cast<float>(col) * (kCardW + kGapX), top + static_cast<float>(row) * (kCardH + kGapY) - scroll, kCardW, kCardH};
	}
	static int cell_count(const Listing &l) { return static_cast<int>(l.rows.size()); }
	// how tall the scrolled content is: the rows, and the footer line while pages are still coming
	static float content_height(const Listing &l, int cells) { return kGridMetrics.content_height(cells) + (l.fetching && cells > 0 ? kFooterH : 0.0f); }
	float focus_amount(int i) const {
		if (depth_.focused() < 0)
			return 0.0f;
		return std::clamp((depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f);
	}

	// ---- sort ----
	void open_sort(hui::ui::Feedback &fb) {
		sort_open_ = true;
		sort_focus_ = static_cast<int>(shared_->sort);
		sort_pill_.snap(sort_row(sort_focus_));
		fb.play(Cue::modal_open);
	}

	// ---- search ----
	void open_search(hui::ui::Feedback &fb) {
		search_open_ = true;
		search_zone_ = 0;
		scope_focus_ = shared_->all ? 1 : 0;
		keys_.enter();
		keys_.set_focus(2, 0, true);
		fb.play(Cue::modal_open);
	}
	// Leaving the search: what was typed stays; the scope's libraries are loaded if they are not yet
	void finish_search() {
		if (!shared_->all)
			return;
		for (int i = 0; i < lib::kProviderCount; i++)
			if (hub().signed_in(static_cast<lib::Provider>(i)))
				hub().ensure(static_cast<lib::Provider>(i));
	}

	void input_grid(const SectionFrame &f, const Listing &l, Mode m);
	void input_sort(const SectionFrame &f);
	void input_search(const SectionFrame &f);
	void build_hints(Mode m, const Listing &l);

	// ---- drawing ----
	void draw_header(const SectionDraw &d, const Listing &l, Mode m) const;
	void draw_banners(const SectionDraw &d, const Listing &l, float top) const;
	void draw_grid(const SectionDraw &d, const Listing &l, float top) const;
	void draw_card(const SectionDraw &d, const lib::Entry &e, int index, const Rect &c) const;
	void draw_footer(const SectionDraw &d, const Listing &l, float y) const;
	void draw_skeletons(const SectionDraw &d, const Listing &l, float top) const;
	void draw_state_card(const SectionDraw &d, const Listing &l, Mode m) const;
	void draw_pill(const SectionDraw &d, Button glyph, const std::string &text, float right, float cy, float *left) const;
	float draw_quick_chips(const SectionDraw &d, float right, float cy) const;
	// debrid-manager: the focus light. Where the quick filter chips sit (draw_header lays them out from the right edge, after the two pills)
	static float pill_width(const hui::ui::Fonts &fonts, Button glyph, const std::string &text);
	std::string search_label() const;
	std::array<Rect, lib::kQuickCount> quick_chip_rects(float right, float cy) const;
	Rect quick_chip_rect(int index) const;
	void draw_sort(const SectionDraw &d) const;
	void draw_search(const SectionDraw &d) const;

	SectionContext &context_;
	SectionId id_;
	lib::Provider provider_ = lib::Provider::TorBox;
	std::shared_ptr<LibraryShared> shared_;

	bool connected_ = false, status_known_ = false, signed_in_ = false;
	Mode mode_ = Mode::Loading;
	Primary primary_ = Primary::None;
	int cells_ = 0;
	bool want_rail_ = false;
	bool grid_reset_ = false;
	float time_ = 0.0f;

	// the grid
	int cell_ = 0;
	std::string focus_key_, last_focus_;
	bool was_focused_ = false;   // the pad had the content last frame: moving in from the rail counts as entering the library
	std::string updated_;        // "Updated 3 min ago" under the status line, empty while the library has not loaded
	FocusDepth depth_;
	hui::ui::Scroller scroll_;
	hui::HeldStep pages_;     // L2 / R2: a screenful at a time, faster while held
	HoldRamp ramp_;           // up / down held: more rows a step
	HoldRamp page_ramp_;      // L2 / R2 held: more screenfuls a step
	int bar_ = -1;       // the focused quick filter chip, or -1 when the pad is on the grid
	int bar_last_ = 0;   // where the pad comes back to the chips
	FocusDepth bar_depth_;
	float focus_age_ = 0.0f;
	Rect focus_rect_;
	std::vector<Hint> hints_;
	std::array<hui::ui::Skeleton, kSkeletonCards> skeleton_;

	// the sort menu
	bool sort_open_ = false;
	Presence sort_amount_;
	int sort_focus_ = 0;
	hui::ui::SpringRect sort_pill_;

	// the search
	bool search_open_ = false;
	Presence search_amount_;
	int search_zone_ = 0;   // 0 the keyboard, 1 the scope chips
	int scope_focus_ = 0;
	hui::ui::Keyboard keys_;

	ItemPanel panel_;   // the open item: its files, and the questions before anything starts
};

// ---------- update ----------

void LibrarySection::update(const SectionFrame &f) {
	const float dt = f.dt;
	const bool reduced = context_.reduced_motion;
	time_ += dt;
	hub().update(f.snapshot);
	connected_ = f.snapshot.connected();
	status_known_ = f.snapshot.status.has();
	signed_in_ = hub().signed_in(provider_);
	want_rail_ = false;

	// The whole cloud: every signed-in provider is asked for, page after page, as soon as the library is open (the hub goes on by
	// itself from there, whatever is on screen). Asking again is free.
	if (connected_ && status_known_) {
		for (int i = 0; i < lib::kProviderCount; i++)
			if (hub().signed_in(static_cast<lib::Provider>(i)))
				hub().ensure(static_cast<lib::Provider>(i));
	}
	// The libraries keep themselves current while they are on screen (core/library_hub.hpp): the provider shown, or every signed-in one in an
	// All providers search. Nothing on screen is disturbed by it: the listing is keyed, so the focused card, the details panel, the search
	// and the sort stay where they are.
	if (connected_ && status_known_) {
		LibraryHub::Screen screen;
		if (shared_->all) {
			for (int i = 0; i < lib::kProviderCount; i++)
				screen.on[static_cast<size_t>(i)] = hub().signed_in(static_cast<lib::Provider>(i));
		} else {
			screen.on[static_cast<size_t>(provider_)] = signed_in_;
		}
		screen.entered = f.focused && !was_focused_;
		if (context_.navigation.resumed)
			hub().came_back();
		hub().keep_fresh(screen);
	}
	was_focused_ = f.focused;
	const Listing &l = listing();
	mode_ = mode(l);
	primary_ = primary_of(mode_, l);
	cells_ = mode_ == Mode::Grid ? cell_count(l) : 0;
	updated_ = mode_ == Mode::Grid || mode_ == Mode::Empty ? hub().updated_text(provider_, shared_->all) : std::string();

	// the focused card keeps its place when the list changes under it (pages arrive, a refresh puts entries above it, a search narrows it)
	if (cells_ > 0) {
		const Followed card = follow_card(cells_, cell_, focus_key_, [&](int i) -> const std::string & { return l.rows[static_cast<size_t>(i)]->key; }, kGridMetrics);
		// A grid that is scrolled goes with its card: entries that came in above it move the rows the user is looking at down, and they are
		// not to jump. At the very top there is nothing to hold still: the new entries are the first thing seen.
		if (card.shift != 0.0f && scroll_.position.target > 0.0f) {
			scroll_.position.target = std::max(0.0f, scroll_.position.target + card.shift);
			scroll_.position.value = std::max(0.0f, scroll_.position.value + card.shift);
		}
		cell_ = card.cell;
		cell_ = std::clamp(cell_, 0, cells_ - 1);
		focus_key_ = static_cast<size_t>(cell_) < l.rows.size() ? l.rows[static_cast<size_t>(cell_)]->key : std::string();
	} else {
		cell_ = 0;
	}

	// ---- the pad ----
	const bool panel_had_pad = panel_.input(f);
	// what the screens share is what the title keeps for next time
	shared_->prefs.sort = shared_->sort;
	shared_->prefs.quick = shared_->quick;
	if (f.focused && !panel_had_pad) {
		if (sort_open_)
			input_sort(f);
		else if (search_open_)
			input_search(f);
		else
			input_grid(f, l, mode_);
	}
	if (grid_reset_) {
		grid_reset_ = false;
		cell_ = 0;
		focus_key_.clear();
	}
	// what the pad chose is what the card keeps (the list may change under it, see above)
	if (cells_ > 0) {
		cell_ = std::clamp(cell_, 0, cells_ - 1);
		if (static_cast<size_t>(cell_) < l.rows.size())
			focus_key_ = l.rows[static_cast<size_t>(cell_)]->key;
	}

	// ---- motion ----
	// debrid-manager: Polish P2. Panels open on the theme's spring and close faster (Reduce motion: a plain fade), core/motion.hpp
	auto approach = [&](Presence &value, bool open) { value.step(open, dt, reduced); };
	panel_.animate(f);
	approach(sort_amount_, sort_open_);
	approach(search_amount_, search_open_);

	if (depth_.count() != cells_)
		depth_.resize(cells_);
	// only the cards on screen (and two rows each side) are stepped; the thousands behind them rest
	{
		const float view_h = kArea.y + kArea.h - grid_top(l, mode_);
		const GridSpan near = visible_span(cells_, kGridMetrics, scroll_.offset(), view_h, 2.0f * (kCardH + kGapY));
		depth_.window(near.first, near.last);
	}
	depth_.focus(f.focused && mode_ == Mode::Grid && bar_ < 0 ? cell_ : -1);
	depth_.update(dt, reduced);
	if (!bar_usable(mode_))
		bar_ = -1;
	if (bar_depth_.count() != lib::kQuickCount)
		bar_depth_.resize(lib::kQuickCount);
	bar_depth_.focus(f.focused && bar_ >= 0 && !panel_.is_open() && !sort_open_ && !search_open_ ? bar_ : -1);
	bar_depth_.update(dt, reduced);

	const float top = grid_top(l, mode_);
	const float view = kArea.y + kArea.h - top;
	const float content = content_height(l, cells_);
	if (cells_ > 0) {
		const float start = static_cast<float>(cell_ / 2) * (kCardH + kGapY);
		// the last row brings the footer into view with it (it cannot take the focus, so nothing else would scroll to it)
		const bool last_row = cell_ / 2 == (cells_ - 1) / 2;
		scroll_.reveal(start, last_row ? content : start + kCardH, view, kFadeH + 8.0f, content);
	}
	scroll_.update(dt);
	if (reduced)
		scroll_.position.snap(scroll_.position.target);

	if (focus_key_ != last_focus_) {
		last_focus_ = focus_key_;
		focus_age_ = 0.0f;
	}
	focus_age_ += dt;

	// where the amber light goes
	focus_rect_ = {};
	if (cells_ > 0 && f.focused && bar_ < 0) {
		// the card, as much of it as the area shows
		const Rect c = cell_rect(top, cell_, scroll_.offset());
		const float y0 = std::max(c.y, kArea.y), y1 = std::min(c.y + c.h, kArea.y + kArea.h);
		focus_rect_ = {c.x, y0, c.w, std::max(y1 - y0, 0.0f)};
	} else if (f.focused && bar_ >= 0 && bar_usable(mode_)) {
		focus_rect_ = quick_chip_rect(bar_);
	}

	for (hui::ui::Skeleton &s : skeleton_) {
		s.style.reduced_motion = reduced;
		s.update(dt);
	}
	for (size_t i = 0; i < skeleton_.size(); i++) {
		const Rect c = cell_rect(top, static_cast<int>(i), 0.0f);
		skeleton_[i].set_bounds({c.x + 24.0f, c.y + 32.0f, c.w - 48.0f, 84.0f});
	}
	sort_pill_.target(sort_row(sort_focus_));
	sort_pill_.update(dt);
	if (reduced)
		sort_pill_.snap(sort_row(sort_focus_));

	if (search_open_ || search_amount_ > 0.02f) {
		keys_.style.reduced_motion = reduced;
		keys_.set_length(character_count(shared_->query));
		keys_.set_active(search_zone_ == 0);
		keys_.update(dt);
	}

	build_hints(mode_, l);
}

void LibrarySection::build_hints(Mode m, const Listing &l) {
	hints_.clear();
	if (panel_.is_open()) {
		for (const Hint &h : panel_.hints())
			hints_.push_back(h);
		return;
	}
	if (sort_open_) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (search_open_) {
		if (search_zone_ == 0) {
			hints_.push_back({Button::cross, "Type"});
			hints_.push_back({Button::square, "Delete"});
			hints_.push_back({Button::triangle, "Space"});
			hints_.push_back({Button::l2, "Shift / Symbols", Button::r2});
		} else {
			hints_.push_back({Button::dpad, "Choose"});
			hints_.push_back({Button::cross, "Select"});
		}
		return;
	}
	if (primary_ != Primary::None)
		hints_.push_back({Button::cross, primary_ == Primary::SignIn ? "Sign in" : primary_ == Primary::Retry ? "Try again" : "Select"});
	if (!sort_and_search_on(m))
		return;
	if (bar_ >= 0)
		hints_.push_back({Button::cross, shared_->quick.has(static_cast<lib::Quick>(bar_)) ? "Turn off" : "Turn on"});
	else if (m == Mode::Grid && static_cast<size_t>(cell_) < l.rows.size())
		hints_.push_back({Button::cross, lib::capabilities(*l.rows[static_cast<size_t>(cell_)]).multiple ? "View files" : "Details"});
	hints_.push_back({Button::square, "Sort"});
	hints_.push_back({Button::triangle, "Search"});
	// a grid of more than a screenful: L2 / R2 turn pages (Refresh and Go to top are in the OPTIONS menu)
	if (m == Mode::Grid && bar_ < 0 && l.rows.size() > 8)
		hints_.push_back({Button::l2, "Page", Button::r2});
}

// ---------- the pad ----------

void LibrarySection::input_grid(const SectionFrame &f, const Listing &l, Mode m) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	// how long up or down (the D-pad or the left stick) and L2 / R2 have been held: the longer, the further a step goes
	ramp_.update(pad.is_held(Action::up) || pad.stick_y < -0.6f ? -1 : pad.is_held(Action::down) || pad.stick_y > 0.6f ? 1 : 0, f.dt);
	page_ramp_.update(pad.is_held(Action::jump_next) ? 1 : pad.is_held(Action::jump_prev) ? -1 : 0, f.dt);
	if (bar_ >= 0 && bar_usable(m)) {
		// the quick filter chips
		const int before = bar_;
		switch (pad.nav) {
		case Direction::left:
			if (bar_ == 0)
				want_rail_ = true;
			else
				bar_--;
			break;
		case Direction::right:
			if (bar_ + 1 < lib::kQuickCount)
				bar_++;
			break;
		case Direction::down: bar_ = -1; break;
		default: break;
		}
		if (bar_ != before)
			f.feedback.play(Cue::focus);
		if (bar_ >= 0)
			bar_last_ = bar_;
		if (bar_ >= 0 && pad.is_pressed(Action::confirm)) {
			shared_->quick.toggle(static_cast<lib::Quick>(bar_));
			reset_focus();
			f.feedback.play(Cue::select);
		}
	} else if (m == Mode::Grid) {
		int next = cell_;
		const int step_rows = ramp_.rows();
		switch (pad.nav) {
		case Direction::left:
			if (cell_ % 2 == 0)
				want_rail_ = true;
			else
				next = cell_ - 1;
			break;
		case Direction::right:
			if (cell_ % 2 == 0 && cell_ + 1 < cells_)
				next = cell_ + 1;
			break;
		case Direction::down: next = move_rows(cell_, cells_, kGridMetrics, step_rows, 1); break;
		case Direction::up:
			if (cell_ >= 2) {
				next = move_rows(cell_, cells_, kGridMetrics, step_rows, -1);
			} else if (!(pad.nav_repeat && step_rows > 1)) {   // a held up that has reached the top does not go on into the chips
				bar_ = bar_last_;
				f.feedback.play(Cue::focus);
			}
			break;
		default: break;
		}
		// L2 / R2: a screenful of rows up or down, the cursor keeping its place on the screen; held, the steps come faster, and after
		// about 0.4 s they are several screenfuls
		if (const int page = pages_.step(pad, f.dt)) {
			const float view_h = kArea.y + kArea.h - grid_top(l, m);
			const int to = move_rows(cell_, cells_, kGridMetrics, rows_per_page(view_h, kGridMetrics) * page_ramp_.rows(), page);
			if (to != cell_) {
				// the content moves with the cursor, so it stays where it was on the screen (the scroll then keeps it in view)
				const float moved = static_cast<float>(to / 2 - cell_ / 2) * kGridMetrics.pitch();
				const float last = std::max(0.0f, content_height(l, cells_) - view_h);
				scroll_.position.target = std::clamp(scroll_.position.target + moved, 0.0f, last);
				cell_ = to;
				next = to;
				f.feedback.play(pages_.repeating() ? Cue::focus : Cue::tab);
			}
		}
		if (next != cell_) {
			cell_ = next;
			f.feedback.play(Cue::focus);
		}
		if (pad.is_pressed(Action::confirm) && static_cast<size_t>(cell_) < l.rows.size()) {
			panel_.open(*l.rows[static_cast<size_t>(cell_)]);
			f.feedback.play(Cue::select);
		}
	} else {
		if (pad.nav == Direction::left)
			want_rail_ = true;
		if (pad.nav == Direction::up && bar_usable(m)) {
			bar_ = bar_last_;
			f.feedback.play(Cue::focus);
		}
		if (pad.is_pressed(Action::confirm))
			run_primary(primary_, f.feedback);
	}
	if (!sort_and_search_on(m))
		return;
	if (pad.is_pressed(Action::west))
		open_sort(f.feedback);
	else if (pad.is_pressed(Action::north))
		open_search(f.feedback);
}

void LibrarySection::input_sort(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	if (pad.nav == Direction::up && sort_focus_ > 0) {
		sort_focus_--;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::down && sort_focus_ + 1 < lib::kSortCount) {
		sort_focus_++;
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm)) {
		shared_->sort = static_cast<lib::Sort>(sort_focus_);
		sort_open_ = false;
		reset_focus();
		f.feedback.play(Cue::select);
	}
}

void LibrarySection::input_search(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	if (search_zone_ == 0) {
		const hui::ui::Event ev = keys_.handle(pad, f.feedback);
		if (ev == hui::ui::Event::activated) {
			search_open_ = false;
			finish_search();
		} else if (ev != hui::ui::Event::moved && pad.nav == Direction::up && keys_.focus_row() == 0) {
			search_zone_ = 1;
			f.feedback.play(Cue::focus);
		}
		return;
	}
	if (pad.nav == Direction::left && scope_focus_ > 0) {
		scope_focus_--;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::right && scope_focus_ < 2) {
		scope_focus_++;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::down) {
		search_zone_ = 0;
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm)) {
		switch (scope_focus_) {
		case 0: shared_->all = false; break;
		case 1:
			shared_->all = true;
			finish_search();
			break;
		default: shared_->query.clear(); break;
		}
		reset_focus();
		f.feedback.play(Cue::select);
	}
}

// ---------- drawing ----------

float LibrarySection::pill_width(const hui::ui::Fonts &fonts, Button glyph, const std::string &text) {
	const float gsize = 34.0f;
	return 18.0f + hui::ui::button_width(glyph, gsize) + 12.0f + fonts.semibold.measure(text, 24.0f) + 22.0f;
}

void LibrarySection::draw_pill(const SectionDraw &d, Button glyph, const std::string &text, float right, float cy, float *left) const {
	const Tokens &k = tokens();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float gsize = 34.0f;
	const float gw = hui::ui::button_width(glyph, gsize);
	const float w = pill_width(context_.fonts, glyph, text);
	const Rect r{right - w, cy - 26.0f, w, 52.0f};
	d.list.bordered_rect(r, 26.0f, k.raised.with_alpha(0.9f), 1.5f, k.line);
	hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
	hui::ui::draw_button(d.list, context_.fonts, style, glyph, r.x + 18.0f, cy, gsize);
	hui::ui::text(d.list, font, text, r.x + 18.0f + gw + 12.0f, baseline(cy, 24.0f), 24.0f, k.text);
	*left = r.x;
}

std::string LibrarySection::search_label() const {
	std::string search = shared_->query.empty() ? (shared_->all ? "All providers" : "Search") : "\"" + shared_->query + "\"";
	return fitted(context_.fonts.semibold, search, 24.0f, 300.0f);
}

// The chips, right-aligned to `right`, one after the other with their gaps
std::array<Rect, lib::kQuickCount> LibrarySection::quick_chip_rects(float right, float cy) const {
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float size = 22.0f, h = 44.0f, pad = 18.0f, gap = 8.0f;
	std::array<Rect, lib::kQuickCount> r{};
	float x = right;
	for (int i = lib::kQuickCount - 1; i >= 0; i--) {
		const float w = font.measure(lib::quick_label(static_cast<lib::Quick>(i)), size) + 2.0f * pad;
		x -= w;
		r[static_cast<size_t>(i)] = {x, cy - h / 2.0f, w, h};
		x -= gap;
	}
	return r;
}

Rect LibrarySection::quick_chip_rect(int index) const {
	// the sort pill sits at the right edge, the search pill 14 px left of it, the chips 14 px left of that (draw_header)
	const float cy = kArea.y + 30.0f;
	const float sort_w = pill_width(context_.fonts, Button::square, lib::sort_label(shared_->sort));
	const float search_w = pill_width(context_.fonts, Button::triangle, search_label());
	const float right = kArea.x + kArea.w - sort_w - 14.0f - search_w - 14.0f;
	return quick_chip_rects(right, cy)[static_cast<size_t>(std::clamp(index, 0, lib::kQuickCount - 1))];
}

void LibrarySection::draw_header(const SectionDraw &d, const Listing &l, Mode m) const {
	const Tokens &k = tokens();
	if (m == Mode::SignedOut || m == Mode::Refused || (m == Mode::Loading && !signed_in_))
		return;
	float left = kArea.x + kArea.w;
	const std::string sort = lib::sort_label(shared_->sort);
	draw_pill(d, Button::square, sort, kArea.x + kArea.w, kArea.y + 30.0f, &left);
	float left2 = left;
	draw_pill(d, Button::triangle, search_label(), left - 14.0f, kArea.y + 30.0f, &left2);
	left2 = draw_quick_chips(d, left2 - 14.0f, kArea.y + 30.0f);
	// the status line, as wide as the pills and chips leave room; "All providers" leads it when the scope is wider than
	// this provider and there is room for both
	const float width = left2 - kArea.x - 24.0f;
	float x = kArea.x;
	if (shared_->all && width > 480.0f) {
		x += hui::ui::text(d.list, context_.fonts.display, "All providers", x, kArea.y + 42.0f, 32.0f, k.text) + 22.0f;
	}
	if (m != Mode::Error)  // the error card says it
		hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, l.status, 28.0f, width - (x - kArea.x)), x, kArea.y + 41.0f, 28.0f, k.muted);
	// how fresh the list is, quietly under it: the library keeps itself current (core/library_hub.hpp)
	if (!updated_.empty())
		hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, updated_, 24.0f, width), kArea.x, kArea.y + 73.0f, 24.0f, k.muted.with_alpha(0.72f));
}

// The PS4 / PS5 / FPKG / PKG / PPSA toggles, right-aligned to `right`; returns the left edge. Amber when on, graphite when off.
float LibrarySection::draw_quick_chips(const SectionDraw &d, float right, float cy) const {
	const Tokens &k = tokens();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float size = 22.0f, h = 44.0f, gap = 8.0f;
	const std::array<Rect, lib::kQuickCount> r = quick_chip_rects(right, cy);
	const float x = r[0].x;
	Painter paint(d.list, context_.fonts, context_.theme);
	// the focused chip last, so its lift is not cut by a neighbour
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < lib::kQuickCount; i++) {
			if ((i == bar_depth_.focused()) != (pass == 1))
				continue;
			const bool on = shared_->quick.has(static_cast<lib::Quick>(i));
			DepthScope scope(d.list, r[i], bar_depth_, i);
			if (on)
				d.list.rounded_rect(r[i], h / 2.0f, scope.tint(k.accent));
			else
				d.list.bordered_rect(r[i], h / 2.0f, scope.tint(k.raised.with_alpha(0.9f)), 1.5f, scope.tint(k.line));
			const float amount = bar_depth_.focused() == i ? std::clamp((bar_depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
			paint.focus_ring(r[i], h / 2.0f, amount);
			hui::ui::text(d.list, font, lib::quick_label(static_cast<lib::Quick>(i)), r[i].cx(), baseline(cy, size), size, scope.tint(on ? k.accent_text : k.text), Align::center);
		}
	}
	return x + gap;
}

void LibrarySection::draw_banners(const SectionDraw &d, const Listing &l, float top) const {
	const Tokens &k = tokens();
	float y = kArea.y + kHeaderH;
	const int shown = static_cast<int>(std::min<size_t>(l.failures.size(), 2));
	for (int i = 0; i < shown; i++) {
		const LibraryHub::Failure &fail = l.failures[static_cast<size_t>(i)];
		const Rect r{kArea.x, y, kArea.w, kBannerH};
		d.list.bordered_rect(r, 14.0f, k.danger.with_alpha(0.10f), 1.5f, k.danger.with_alpha(0.5f));
		const std::string text = std::string(lib::provider_title(fail.provider)) + " " + lib::source_name(fail.source) + " could not be loaded: " +
		                         fail.message + ". Menu > Refresh library goes on.";
		hui::ui::text(d.list, context_.fonts.semibold, fitted(context_.fonts.semibold, text, 24.0f, r.w - 40.0f), r.x + 20.0f, baseline(r.cy(), 24.0f), 24.0f,
		              k.danger);
		y += kBannerH + 8.0f;
	}
	if (l.failures.size() > 2) {
		const Rect r{kArea.x, y, kArea.w, kBannerH};
		const std::string text = "and " + std::to_string(l.failures.size() - 2) + " more could not be loaded";
		hui::ui::text(d.list, context_.fonts.semibold, text, r.x + 20.0f, baseline(r.cy(), 24.0f), 24.0f, k.muted);
	}
	(void)top;
}

void LibrarySection::draw_card(const SectionDraw &d, const lib::Entry &e, int index, const Rect &c) const {
	const Tokens &k = tokens();
	const float f = focus_amount(index);
	DepthScope scope(d.list, c, depth_, index);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	if (scope.dim() > 0.0f)
		d.list.rounded_rect(c, context_.theme.radius_card, Color{0.0f, 0.0f, 0.0f, scope.dim()});
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, f);

	// the icon
	const Rect box{c.x + 24.0f, c.y + (c.h - 84.0f) / 2.0f, 84.0f, 84.0f};
	d.list.rounded_rect(box, 20.0f, scope.tint(mix(k.raised, k.accent, 0.12f * f)));
	draw_glyph(d.list, glyph_of(e), box.cx(), box.cy(), scope.tint(mix(k.muted, k.accent, 0.35f + 0.65f * f)));

	// the title: cut with an ellipsis, or scrolled slowly when the card has the focus and the name is longer
	const float tx = c.x + 130.0f, tw = c.w - 130.0f - 28.0f;
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float full = font.measure(e.name, 28.0f);
	const float ty = c.y + 46.0f;
	if (full > tw && f > 0.9f && !context_.reduced_motion && focus_age_ > 0.8f) {
		const float over = full - tw, speed = 90.0f;
		const float cycle = over / speed + 1.6f;
		const float t = std::fmod(focus_age_ - 0.8f, cycle + 0.8f);
		const float offset = std::min(t * speed, over);
		d.list.push_clip({tx, c.y + 14.0f, tw, 44.0f});
		hui::ui::text(d.list, font, e.name, tx - offset, ty, 28.0f, scope.tint(k.text));
		d.list.pop_clip();
	} else {
		hui::ui::text(d.list, font, fitted(font, e.name, 28.0f, tw), tx, ty, 28.0f, scope.tint(k.text));
	}
	hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, item_meta(hub(), e), 24.0f, tw), tx, c.y + 84.0f, 24.0f, scope.tint(k.muted));

	// the chips: where it is from (and the provider when every provider is listed) and its state
	float x = tx;
	const float cy = c.y + c.h - 34.0f;
	if (shared_->all)
		x += item_chip(d.list, context_.fonts, x, cy, lib::provider_title(e.provider), scope.tint(k.accent)) + 10.0f;
	x += item_chip(d.list, context_.fonts, x, cy, lib::source_label(e.source), scope.tint(k.muted)) + 10.0f;
	Color tone = k.success;
	std::string state = "Ready";
	if (e.state == lib::State::Busy) {
		tone = k.accent;
		state = e.state_text.empty() ? "Working" : e.state_text;
	} else if (e.state == lib::State::Failed) {
		tone = k.danger;
		state = "Failed";
	}
	if (e.state != lib::State::Ready || e.ready)
		item_chip(d.list, context_.fonts, x, cy, fitted(font, state, 24.0f, 180.0f), scope.tint(tone));
}

// The line after the last row while pages are still coming. It is not a card and takes no focus.
void LibrarySection::draw_footer(const SectionDraw &d, const Listing &l, float y) const {
	const Tokens &k = tokens();
	const std::string text = "Loading your library\xE2\x80\xA6 " + std::to_string(l.fetched) + " so far";
	// three dots that breathe, so a long wait does not look stuck (Reduce motion: still)
	const float cx = kArea.cx(), cy = y + kFooterH / 2.0f + 2.0f;
	const float w = context_.fonts.regular.measure(text, 26.0f);
	for (int i = 0; i < 3; i++) {
		const float pulse = context_.reduced_motion ? 0.7f : 0.45f + 0.55f * hui::ui::breathe(d.time * 1.1f + static_cast<float>(i) * 0.16f, 1.0f);
		d.list.circle(cx - w / 2.0f - 38.0f + static_cast<float>(i) * 14.0f, cy - 2.0f, 4.0f, k.accent.with_alpha(0.8f * pulse));
	}
	hui::ui::text(d.list, context_.fonts.regular, text, cx + 12.0f, baseline(cy, 26.0f), 26.0f, k.muted, Align::center);
}

void LibrarySection::draw_grid(const SectionDraw &d, const Listing &l, float top) const {
	const float bottom = kArea.y + kArea.h;
	const float scroll = scroll_.offset();
	const float x0 = kArea.x - 24.0f, w = kArea.w + 48.0f;
	const int focused = depth_.focused();
	// what the pad and the update saw last frame may be more than what the listing holds now (a filter was just turned on): never past the rows
	const int cells = std::min(cells_, static_cast<int>(l.rows.size()));

	// only the cards on screen, and one row of margin (a thousand pages of them would cost a thousand pages of layout): the work follows the
	// rows the view shows, not the items there are
	const GridSpan on_screen = visible_span(cells, kGridMetrics, scroll, bottom - top, kCardH + kGapY);

	// the cards that touch the clip, the focused one last so its lift is not cut by a neighbour
	auto draw_cards = [&](float y0, float y1) {
		d.list.push_clip({x0, y0, w, y1 - y0});
		for (int pass = 0; pass < 2; pass++) {
			for (int i = on_screen.first; i < on_screen.last; i++) {
				if ((i == focused) != (pass == 1))
					continue;
				const Rect c = cell_rect(top, i, scroll);
				if (c.y + c.h < y0 - 24.0f || c.y > y1 + 24.0f)
					continue;
				draw_card(d, *l.rows[static_cast<size_t>(i)], i, c);
			}
		}
		// the footer: where the last row ends, while pages are still coming
		if (l.fetching) {
			const float y = top + kGridMetrics.content_height(cells) - scroll;
			if (y < y1 + 24.0f && y + kFooterH > y0 - 24.0f)
				draw_footer(d, l, y);
		}
		d.list.pop_clip();
	};

	// debrid-manager: Polish P4. A row cut by the edge of the area dissolves over kFadeH instead of ending in a hard line: the cards are
	// drawn once, and the shell lays the background back over the cut edge, more and more opaque toward it (EdgeFade)
	const float content_bottom = top + content_height(l, cells) - scroll;
	const bool fade_top = scroll > 0.5f;
	const bool fade_bottom = content_bottom > bottom + 0.5f;
	draw_cards(fade_top ? top : top - 12.0f, fade_bottom ? bottom : bottom + 6.0f);
	d.fade = EdgeFade{{x0, top, w, bottom - top}, kFadeH, fade_top, fade_bottom};
}

void LibrarySection::draw_skeletons(const SectionDraw &d, const Listing &l, float top) const {
	const Tokens &k = tokens();
	Painter paint(d.list, context_.fonts, context_.theme);
	hui::ui::Canvas canvas{d.list, context_.fonts, 0, d.time};
	float bottom = top;
	for (int i = 0; i < kSkeletonCards; i++) {
		const Rect c = cell_rect(top, i, 0.0f);
		if (c.y + c.h > kArea.y + kArea.h + 20.0f)
			break;
		paint.panel(c);
		skeleton_[static_cast<size_t>(i)].draw(canvas);
		bottom = c.y + c.h;
	}
	// Nothing to show yet, and no button: the pages come by themselves, and a search or a filter takes in each one as it arrives
	if (signed_in_ && status_known_) {
		const std::string text = l.fetched > 0 ? "Still loading your library\xE2\x80\xA6 " + std::to_string(l.fetched) + " so far" : "Loading your library\xE2\x80\xA6";
		hui::ui::text(d.list, context_.fonts.semibold, text, kArea.cx(), baseline(bottom + 54.0f, 30.0f), 30.0f, k.muted, Align::center);
	}
}

void LibrarySection::draw_state_card(const SectionDraw &d, const Listing &l, Mode m) const {
	const Tokens &k = tokens();
	std::string headline, body;
	const char *provider = lib::provider_title(provider_);
	if (m == Mode::SignedOut) {
		if (hub().sign_in_available(provider_)) {
			headline = std::string("Sign in to ") + provider;
			body = signin_help(lib::section_of(provider_));
		} else {
			headline = std::string(provider) + " is not available";
			body = "This build of Debrid Manager cannot sign in to " + std::string(provider) + ".";
		}
	} else if (m == Mode::Refused) {
		headline = std::string("Sign in to ") + provider + " again";
		body = std::string(provider) + " no longer accepts this console's sign-in.";
	} else if (m == Mode::Error) {
		headline = std::string("Could not load ") + (shared_->all ? "your libraries" : provider);
		body = l.failures.empty() ? std::string("Something went wrong.") : l.failures.front().message;
	} else if (filtering()) {
		headline = "No matches";
		const std::string where = std::string("Nothing in ") + (shared_->all ? "your libraries" : provider);
		if (shared_->query.empty())
			body = where + " matches the filters that are on.";
		else
			body = where + " matches \"" + shared_->query + "\"" + (shared_->quick.any() ? " with the filters on." : ".");
		if (l.partial)
			body += " Part of your library did not load, so a match may be missing.";
	} else {
		headline = "Nothing here yet";
		body = std::string("What you add on ") + provider + " shows up here.";
	}
	const Primary primary = primary_;
	const float w = 860.0f;
	const std::vector<std::string> body_lines = context_.fonts.regular.font->wrap(body, 26.0f, w - 120.0f);
	const int n_lines = static_cast<int>(std::min<size_t>(std::max<size_t>(body_lines.size(), 1), 4));
	const float body_end = 252.0f + 36.0f * static_cast<float>(n_lines - 1) + 14.0f;
	const float h = primary == Primary::None ? body_end + 44.0f : body_end + 28.0f + 64.0f + 36.0f;
	const Rect card{kArea.cx() - w / 2.0f, kArea.y + 90.0f, w, h};
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(card);
	const float icon_y = card.y + 92.0f;
	d.list.circle(card.cx(), icon_y, 50.0f, k.accent.with_alpha(0.12f));
	d.list.ring(card.cx(), icon_y, 50.0f, 2.0f, k.accent.with_alpha(0.45f));
	if (m == Mode::Error || m == Mode::Refused)
		draw_warning_icon(d.list, card.cx(), icon_y, 50.0f, k.danger);
	else
		draw_section_icon(d.list, context_.fonts, id_, card.cx(), icon_y, 50.0f, k.accent);
	hui::ui::text(d.list, context_.fonts.display, headline, card.cx(), card.y + 202.0f, 38.0f, k.text, Align::center);
	hui::ui::paragraph(d.list, context_.fonts.regular, body, card.cx(), card.y + 252.0f, 26.0f, w - 120.0f, 36.0f, k.muted, 4, Align::center);
	if (primary != Primary::None) {
		const char *label = primary_label(primary);
		const float bw = std::max(260.0f, context_.fonts.semibold.measure(label, 28.0f) + 90.0f);
		const Rect b{card.cx() - bw / 2.0f, card.y + h - 36.0f - 64.0f, bw, 64.0f};
		lit_button(d.list, paint, b, label, ButtonKind::primary, Look{d.focused ? 1.0f : 0.0f, 0.0f, false});
	}
}

void LibrarySection::draw(const SectionDraw &d) const {
	const Listing &l = listing();
	const Mode m = mode(l);
	d.list.push_opacity(1.0f - kUnderFade * panel_.under());   // debrid-manager: Task 8: the folder picker's glass lets the grid fade back
	draw_header(d, l, m);
	const float top = grid_top(l, m);
	switch (m) {
	case Mode::Grid:
		draw_banners(d, l, top);
		draw_grid(d, l, top);
		break;
	case Mode::Loading: draw_skeletons(d, l, top); break;
	default: draw_state_card(d, l, m); break;
	}
	d.list.pop_opacity();

	if (sort_amount_ > 0.005f)
		draw_sort(d);
	if (search_amount_ > 0.005f)
		draw_search(d);
	panel_.draw(d);   // the open item and its questions, above the rest
}

void LibrarySection::draw_sort(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(sort_amount_);
	DrawList &list = d.overlay;
	const Rect r = sort_panel();
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, r);
	util::panel_content(list, a);
	const Rect p = sort_pill_.value();
	list.shadow({p.x, p.y + 4.0f, p.w, p.h}, 16.0f, 16.0f, k.accent.with_alpha(0.25f));
	list.rounded_rect(p, 16.0f, k.accent);
	for (int i = 0; i < lib::kSortCount; i++) {
		const float y = sort_row(i).y;
		const float under = smooth01(1.0f - std::fabs(p.cy() - (y + 32.0f)) / 60.0f);
		const bool on = under > 0.5f;
		const Color ink = mix(k.text, k.accent_text, under);
		hui::ui::text(list, context_.fonts.semibold, lib::sort_label(static_cast<lib::Sort>(i)), r.x + 40.0f, baseline(y + 32.0f, 28.0f), 28.0f, ink);
		if (static_cast<int>(shared_->sort) == i) {
			// the current order
			list.circle(r.x + r.w - 44.0f, y + 32.0f, 8.0f, on ? k.accent_text : k.accent);
		}
	}
	list.pop_transform();
	list.pop_opacity();
}

void LibrarySection::draw_search(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(search_amount_);
	DrawList &list = d.overlay;
	const Rect P = search_panel();
	util::push_panel(list, P, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, P, 1.0f);   // solid: the blurred icons behind would show as blobs
	util::panel_content(list, a);

	// the field, with the scope beside it
	const Rect field{P.x + 28.0f, P.y + 24.0f, 700.0f, 60.0f};
	const bool caret = std::fmod(d.time, 1.0f) < 0.6f && search_zone_ == 0;
	paint.field(field, shared_->query, caret, Look{search_zone_ == 0 ? 1.0f : 0.0f, 0.0f, false});
	if (shared_->query.empty())
		hui::ui::text(list, context_.fonts.regular, std::string("Search ") + (shared_->all ? "all providers" : lib::provider_title(provider_)),
		              field.x + 22.0f, baseline(field.cy(), 26.0f), 26.0f, k.muted);
	const char *scopes[3] = {"This provider", "All providers", "Clear"};
	float x = field.x + field.w + 24.0f;
	for (int i = 0; i < 3; i++) {
		const float w = context_.fonts.semibold.measure(scopes[i], 24.0f) + 48.0f;
		const Rect c{x, field.cy() - 26.0f, w, 52.0f};
		const bool selected = i == (shared_->all ? 1 : 0);
		const bool focus = search_zone_ == 1 && scope_focus_ == i;
		if (selected)
			list.rounded_rect(c, 26.0f, k.accent);
		else
			list.bordered_rect(c, 26.0f, k.raised.with_alpha(0.8f), 1.5f, k.line);
		hui::ui::text(list, context_.fonts.semibold, scopes[i], c.cx(), baseline(c.cy(), 24.0f), 24.0f, selected ? k.accent_text : k.text, Align::center);
		paint.focus_ring(c, 26.0f, focus ? 1.0f : 0.0f);
		x += w + 12.0f;
	}
	// the keyboard
	hui::ui::Canvas canvas{list, context_.fonts, d.glass_texture, d.time};
	keys_.draw(canvas);
	list.pop_transform();
	list.pop_opacity();
}

std::unique_ptr<Section> make_library_section(SectionContext &context, SectionId id, std::shared_ptr<LibraryShared> shared) {
	return std::make_unique<LibrarySection>(context, id, std::move(shared));
}

} // namespace dm::ui
