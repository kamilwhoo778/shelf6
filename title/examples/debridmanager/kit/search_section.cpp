#include "search_section.hpp"

#include "../core/grid_nav.hpp"
#include "../core/search.hpp"
#include "core/held_step.hpp"
#include "depth.hpp"
#include "icons.hpp"
#include "item_panel.hpp"
#include "light_draw.hpp"
#include "text_viewer.hpp"
#include "theme.hpp"
#include "ui/components/keyboard.hpp"
#include "ui/motion.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string>
#include <unordered_set>
#include <vector>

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
using util::glass_panel;

namespace {

namespace sr = dm::search;

constexpr float kCardW = 648.0f, kCardH = 168.0f, kGapX = 24.0f, kGapY = 20.0f;
constexpr float kHeaderH = 204.0f;
constexpr float kFadeH = 48.0f;
constexpr float kInset = 24.0f;
constexpr char kPlaceholder[] = "Game name, release or title ID";
constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};
const GridMetrics kGridMetrics{2, kCardH, kGapY};
const char *const kDot = "  \xC2\xB7  ";

using util::baseline;
using util::fitted;

std::string joined(const std::vector<std::string> &parts) {
	std::string out;
	for (const std::string &p : parts) {
		if (p.empty())
			continue;
		if (!out.empty())
			out += kDot;
		out += p;
	}
	return out;
}

std::vector<std::string> wrap_name(const hui::ui::FontRef &font, const std::string &text, float size, float width, size_t max_lines) {
	std::vector<std::string> lines;
	std::string line;
	size_t last_break = std::string::npos;
	size_t i = 0;
	while (i < text.size() && lines.size() < max_lines) {
		size_t n = 1;
		while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0) == 0x80)
			n++;
		const std::string ch = text.substr(i, n);
		i += n;
		if (ch == " " && line.empty())
			continue;
		line += ch;
		if (ch == " " || ch == "." || ch == "-" || ch == "_" || ch == "/")
			last_break = line.size();
		if (font.measure(line, size) > width) {
			std::string head, tail;
			if (last_break != std::string::npos && last_break > 0 && last_break < line.size()) {
				head = line.substr(0, last_break);
				tail = line.substr(last_break);
			} else {
				head = line.substr(0, line.size() - n);
				tail = ch;
			}
			while (!head.empty() && head.back() == ' ')
				head.pop_back();
			if (!head.empty())
				lines.push_back(head);
			line = tail;
			last_break = std::string::npos;
		}
	}
	if (!line.empty())
		lines.push_back(line);
	if (lines.size() > max_lines) {
		lines.resize(max_lines);
		lines.back() = font.font->fit(lines.back() + " \xE2\x80\xA6", size, width);
	}
	return lines;
}

std::string format_badge(const sr::Hit &h) {
	const std::string text = lib::lower(sr::hit_text(h));
	auto has = [&](const char *needle) { return text.find(needle) != std::string::npos; };
	if (has("ffpfsc"))
		return "FFPFSC";
	if (has("ffpkg"))
		return "FFPKG";
	if (has("fpkg"))
		return "FPKG";
	if (has(".pkg") || has(" pkg ") || text.ends_with(" pkg"))
		return "PKG";
	if (has("exfat"))
		return "EXFAT";
	if (const std::string kind = sr::extension(h); !kind.empty())
		return kind;
	// scene group: a trailing "-GROUP" token on the title
	const std::string title = h.title;
	const size_t dash = title.rfind('-');
	if (dash != std::string::npos && dash + 1 < title.size()) {
		std::string group;
		for (size_t i = dash + 1; i < title.size(); i++) {
			const char c = title[i];
			if (c == ' ' || c == ']' || c == ')' || c == '(' || c == '[')
				break;
			group += c;
		}
		if (group.size() >= 2 && group.size() <= 16)
			return group;
	}
	return std::string();
}

std::string title_id_badge(const sr::Hit &h) {
	const std::string text = h.title;
	for (const char *prefix : {"PPSA", "CUSA"}) {
		const size_t at = text.find(prefix);
		if (at == std::string::npos)
			continue;
		const size_t len = std::char_traits<char>::length(prefix);
		bool digits = at + len < text.size();
		for (size_t i = at + len; digits && i < text.size() && i < at + len + 5; i++)
			digits = text[i] >= '0' && text[i] <= '9';
		if (digits && at + len + 5 <= text.size())
			return text.substr(at, len + 5);
	}
	return std::string();
}

std::string origin_line(const sr::Hit &h) {
	if (h.source == "knaben")
		return h.origin.empty() ? "Knaben" : "Knaben \xC2\xB7 " + h.origin;
	if (h.source == "btdig" && lib::lower(h.origin) == "btdigg")
		return "BTDigg";
	if (h.source == "btdig")
		return h.origin.empty() ? "BTDigg" : "BTDigg \xC2\xB7 " + h.origin;
	return h.source.empty() ? h.origin : h.source;
}

std::string cache_label(const sr::Hit &h) {
	switch (h.cached) {
	case sr::Cache::Cached: return h.checked ? "Cached" : "Not checked";
	case sr::Cache::NotCached: return h.checked ? "Not cached" : "Not checked";
	case sr::Cache::Unknown: break;
	}
	return "Not checked";
}

Color cache_color(const sr::Hit &h) {
	if (h.cached == sr::Cache::Cached && h.checked)
		return tokens().success;
	if (h.cached == sr::Cache::NotCached && h.checked)
		return tokens().danger;
	return tokens().muted;
}

std::string source_label(const std::string &key) {
	if (key == "knaben")
		return "Knaben";
	if (key == "btdig")
		return "BTDigg";
	return key;
}

std::string source_failure(const std::string &state) {
	if (state == "timeout")
		return "timed out";
	if (state == "rate-limited")
		return "is rate limited";
	return "failed";
}

std::vector<lib::Provider> signed_in_providers(const Snapshot &snapshot) {
	std::vector<lib::Provider> out;
	for (int i = 0; i < lib::kProviderCount; i++) {
		const lib::Provider p = static_cast<lib::Provider>(i);
		if (provider_signed_in(snapshot, lib::section_of(p)))
			out.push_back(p);
	}
	return out;
}

Rect search_panel() { return {kArea.x, kArea.y + kArea.h + 14.0f - 488.0f, kArea.w, 488.0f}; }

class SearchSection final : public Section {
public:
	SearchSection(SectionContext &context, std::shared_ptr<LibraryShared> library)
	    : context_(context), library_(std::move(library)), viewer_(context), panel_(context, library_->hub) {
		keys_.style.theme = keyboard_theme(context_.theme);
		keys_.style.bindings = hui::ui::KeyboardBindings::standard();
		keys_.style.panel = false;
		keys_.style.exits.up = false;
		keys_.style.max_length = 64;
		keys_.style.entrance_step = 0.0f;
		keys_.set_bounds({search_panel().cx() - 520.0f, search_panel().y + 104.0f, 1040.0f, 364.0f});
		keys_.on_text = [this](std::string_view s) {
			query_ += std::string(s);
			reset_focus();
		};
		keys_.on_backspace = [this] {
			util::pop_character(query_);
			reset_focus();
		};
	}

	SectionId id() const override { return SectionId::Search; }

	void enter() override {
		viewer_.close();
		panel_.close();
		hub().reload_settings();   // the panel's dates are written as Settings says
		search_open_ = false;
		started_ = false;
		have_reply_ = false;
		reply_ = sr::Reply{};
		error_.clear();
		refresh_error_.clear();
		loading_ = false;
		quick_ = lib::QuickSet{};
		shown_providers_.clear();
		provider_open_ = false;
		provider_amount_ = 0.0f;
		reset_focus();
		zone_ = Zone::Field;
		chip_ = 0;
		request_query_.clear();
		request_platform_.clear();
		search_requested_ = false;
		focus_results_ = false;
		request_provider_.clear();
	}

	void leave() override {
		viewer_.close();
		panel_.close();
		opening_.clear();   // what is still being added is only announced
		to_open_.clear();
		search_open_ = false;
		loading_ = false;
		if (gen_)
			gen_++;   // answers in flight belong to this visit
	}

	bool focusable() const override { return true; }

	bool dialog_open() const override {
		return provider_open_ || provider_amount_ > 0.02f || search_open_ || search_amount_ > 0.02f || viewer_.visible() || panel_.visible();
	}

	bool wants_rail() const override { return want_rail_; }
	std::span<const Hint> hints(bool focused) const override {
		(void)focused;
		return search_open_ ? keys_hints() : hints_;
	}
	Rect focus_rect() const override { return focus_rect_; }

	bool back() override {
		if (provider_open_) {
			provider_open_ = false;
			return true;
		}
		if (viewer_.is_open())
			return viewer_.back();
		if (panel_.is_open())
			return panel_.back();
		if (search_open_) {
			search_open_ = false;
			if (search_requested_ || quick_.any() || !sr::request_query(query_, quick_).empty())
				start_fresh();
			return true;
		}
		return false;
	}

	RailFacts rail_facts() const override {
		RailFacts facts;
		facts.search_screen = started_ && !dialog_open();
		facts.search_busy = loading_;
		return facts;
	}
	RailResult run_rail_action(RailAction action, hui::ui::Feedback &fb) override {
		if (!rail_facts().search_screen)
			return RailResult::None;
		if (action == RailAction::Search) {
			open_search(fb);
			return RailResult::NeedsFocus;
		}
		if (action == RailAction::Refresh) {
			refresh(fb);
			return RailResult::Done;
		}
		return RailResult::None;
	}

	std::vector<std::string> menu_actions() const override {
		std::vector<std::string> actions{"Go to top"};
		if (started_ && !loading_)
			actions.push_back("Refresh search");
		return actions;
	}
	void run_menu_action(int index, hui::ui::Feedback &fb) override {
		if (index == 0) {
			reset_focus();
			scroll_.position.snap(0.0f);
			zone_ = Zone::Field;
		} else if (index == 1) {
			refresh(fb);
		}
	}

	void update(const SectionFrame &f) override;
	void draw(const SectionDraw &d) const override;

private:
	std::span<const Hint> keys_hints() const { return keys_hints_; }

	bool has_picker() const { return shown_providers_.size() > 1; }

	void update_providers(const Snapshot &snapshot) {
		auto providers = signed_in_providers(snapshot);
		if (providers == shown_providers_)
			return;
		opening_.clear();
		to_open_.clear();
		// A status change must never let Cross commit a different account at the same row.
		provider_open_ = false;
		provider_amount_ = 0.0f;
		shown_providers_ = std::move(providers);
		if (shown_providers_.empty())
			return;
		// A temporary fallback (including a single connected account) leaves the saved choice intact.
		const auto &prefs = context_.prefs;
		for (auto p : shown_providers_) {
			const bool preferred = prefs.search_provider.empty() ? lib::section_of(p) == prefs.provider
			                                                     : lib::provider_id(p) == prefs.search_provider;
			if (preferred) {
				provider_ = p;
				return;
			}
		}
		if (std::find(shown_providers_.begin(), shown_providers_.end(), provider_) == shown_providers_.end())
			provider_ = shown_providers_.front();
	}

	std::string provider_id() const {
		return shown_providers_.empty() ? "" : lib::provider_id(provider_);
	}

	std::string search_target() const {
		if (!request_query_.empty())
			return "\"" + request_query_ + "\"";
		return request_platform_ == "ps4" ? std::string("PS4 PKG") : std::string("PS5 games");
	}

	std::string searching_text() const {
		const char *where = request_query_.empty() ? "Knaben" : "Knaben and BTDigg";
		return search_target() + kDot + where;
	}

	void start_search(bool fresh) {
		if (!started_)
			return;
		const std::string query = sr::request_query(query_, quick_);
		const std::string platform = sr::request_platform(query_, quick_);
		const std::string provider = provider_id();
		// A refresh can keep the grid. A different account or query cannot reuse its actions or badges.
		if (provider != request_provider_ || query != request_query_ || platform != request_platform_) {
			have_reply_ = false;
			reply_ = {};
			visible_.clear();
			cells_ = 0;
			reset_focus();
		}
		const uint64_t id = ++gen_;
		search_requested_ = true;
		loading_ = true;
		error_.clear();
		refresh_error_.clear();
		request_query_ = query;
		request_platform_ = platform;
		request_provider_ = provider;
		context_.results.submit(api::search(request_query_, request_platform_, provider, fresh),
		                        [this, id, fresh](const ActionResult &result) { on_search(id, fresh, result); });
	}

	void start_fresh() {
		start_search(true);
	}

	void refresh(hui::ui::Feedback &fb) {
		if (!started_ || loading_)
			return;
		start_fresh();
		fb.play(Cue::select);
	}

	void on_search(uint64_t id, bool fresh, const ActionResult &result) {
		if (id != gen_)
			return;
		const Reply &r = result.reply;
		if (!r.ok) {
			loading_ = false;
			const std::string message = r.error.empty() ? std::string("Search failed.") : r.error;
			if (fresh && have_reply_)
				refresh_error_ = message;
			else if (!have_reply_)
				error_ = message;
			return;
		}
		sr::Reply parsed = sr::parse_reply(r.json);
		have_reply_ = true;
		reply_ = std::move(parsed);
		loading_ = false;
		refresh_error_.clear();
		error_.clear();
		if (!fresh && reply_.cached_from_cache)
			start_search(true);   // show what is saved at once, then ask the indexes again
	}

	void open_search(hui::ui::Feedback &fb) {
		focus_results_ = false;
		search_open_ = true;
		keys_.enter();
		keys_.set_focus(2, 0, true);
		fb.play(Cue::modal_open);
	}

	void reset_focus() {
		cell_ = 0;
		focus_key_.clear();
		scroll_.position.target = 0.0f;
		grid_reset_ = true;
	}

	bool cached_pill() const { return !shown_providers_.empty() && sr::probeable(provider_); }
	bool cached_only_now() const { return cached_pill() && context_.prefs.search_cached_only; }

	void rebuild_visible() {
		visible_.clear();
		for (const sr::Hit &h : reply_.hits)
			if (sr::shown(h, query_, quick_, request_query_, request_platform_))
				visible_.push_back(&h);
		matches_ = static_cast<int>(visible_.size());
		sr::arrange(visible_, cached_only_now());
		cells_ = static_cast<int>(visible_.size());
	}

	LibraryHub &hub() const { return library_->hub; }

	// ✕ on a result. What the service already has opens with all its files, as in its library, and the player chooses there; anything else
	// is only added to the cloud, where it has to download first. Nothing is downloaded to the console or installed by this press alone.
	void choose(const sr::Hit &h, hui::ui::Feedback &fb) {
		if (shown_providers_.empty() || !pending_.insert(h.hash).second)
			return;
		const lib::Provider p = provider_;
		const bool cached = sr::opens(h, p);
		const bool open = cached || LibraryHub::check_after_add(p);
		opening_ = open ? h.hash : std::string();
		hub().add_result(p, api::search_add(lib::provider_id(p), h.hash, h.magnet, h.title, cached, cached ? "open" : "add"),
		                 [this, open, p, hash = h.hash](const Reply &reply) { on_added(p, hash, open, reply); });
		fb.play(open ? Cue::select : Cue::launch);
	}

	void on_added(lib::Provider p, const std::string &hash, bool open, const Reply &r) {
		pending_.erase(hash);
		const bool wanted = open && opening_ == hash && provider_ == p;   // not when the player left, or chose another result meanwhile
		if (wanted)
			opening_.clear();
		if (!r.ok) {
			context_.toasts.push(r.error.empty() ? "Could not add it to your account." : r.error, ToastKind::Error, 4.0f);
			return;
		}
		const std::string added = std::string("Added to ") + lib::provider_title(p);
		const std::string choose = r.json.str("select_error");
		if (!choose.empty()) {
			context_.toasts.push(added + ", but it does not download yet: choose its files on real-debrid.com (" + choose + ")", ToastKind::Error, 6.0f);
			return;
		}
		if (wanted) {
			to_open_ = hub().open_added(p, r.json);
			if (!to_open_.empty())
				return;   // update() opens it
			context_.toasts.push(added + ". Its files are not ready yet: you will find it in your library.", ToastKind::Info, 6.0f);
			return;
		}
		context_.toasts.push(added, ToastKind::Success, 3.0f);
	}

	// The result that was added is here: its files, over the results. A player who is doing something else by now is only told.
	void open_added(const SectionFrame &f) {
		if (to_open_.empty())
			return;
		const lib::Entry *e = hub().find(to_open_);
		if (e && f.focused && !dialog_open()) {
			panel_.open(*e);
			f.feedback.play(Cue::modal_open);
		} else if (e) {
			context_.toasts.push(std::string("Added to ") + lib::provider_title(e->provider), ToastKind::Success, 3.0f);
		}
		to_open_.clear();
	}

	void open_details(const sr::Hit &h, hui::ui::Feedback &fb) {
		std::vector<std::string> lines;
		lines.push_back(h.title);
		if (cached_pill())
			lines.push_back(std::string(lib::provider_title(provider_)) + kDot + cache_label(h));
		lines.push_back("");
		lines.push_back("== Release ==");
		lines.push_back(h.size != lib::kUnknown ? "Size: " + format_bytes(h.size) : std::string("Size: unknown"));
		if (h.seeders != lib::kUnknown)
			lines.push_back("Seeders: " + std::to_string(h.seeders));
		if (!h.date.empty())
			lines.push_back("Date: " + h.date);
		else if (!h.age_text.empty())
			lines.push_back("Date: " + h.age_text);
		lines.push_back("");
		lines.push_back("== Source ==");
		lines.push_back(origin_line(h));
		lines.push_back("Hash: " + h.hash);
		if (!h.details.empty())
			lines.push_back(h.details);
		viewer_.open("Details", lines, 26.0f);
		fb.play(Cue::modal_open);
	}

	void input_grid(const SectionFrame &f);
	void input_keyboard(const SectionFrame &f);
	void input_provider(const SectionFrame &f);
	static constexpr int kMenuRows = 8;
	static constexpr float kRowHeight = 64.0f;
	Rect provider_panel() const;
	Rect provider_row(int index) const;
	void draw_provider_menu(const SectionDraw &d) const;
	void build_hints();
	const char *action_label(const sr::Hit &h) const;
	// Each row uses the same bounds for the focus light, spring and drawing.
	enum class Zone { Field, Provider, Quick, Cached, Grid };
	static constexpr int kField = 0, kProvider = 1, kQuick = 2;
	static constexpr int kCached = kQuick + lib::kQuickCount;
	int focused_control() const;
	void layout_controls();
	Rect cell_rect(int index) const;
	float grid_top() const { return kArea.y + kHeaderH; }
	float view_h() const { return kArea.h - kHeaderH; }

	void draw_controls(const SectionDraw &d) const;
	void draw_status(const SectionDraw &d) const;
	void draw_grid(const SectionDraw &d, float top) const;
	void draw_card(const SectionDraw &d, const sr::Hit &h, int index, const Rect &c) const;
	void draw_state(const SectionDraw &d, const std::string &headline, const std::string &body, bool warning) const;
	void draw_search(const SectionDraw &d) const;
	float draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const;
	SectionContext &context_;
	std::shared_ptr<LibraryShared> library_;   // the libraries' hub: a result that was added is an item of its library
	TextViewer viewer_;
	ItemPanel panel_;       // the files of the result that was opened
	std::string opening_;   // the result whose files the player is waiting for
	std::string to_open_;   // the key of the item that came of it
	hui::ui::Keyboard keys_;
	std::vector<Hint> keys_hints_;
	std::vector<Hint> hints_;
	hui::ui::Scroller scroll_;
	hui::HeldStep pages_;
	HoldRamp ramp_;
	FocusDepth depth_;
	FocusDepth controls_{kCached + 1};
	std::array<Rect, kCached + 1> bounds_{};
	Presence search_amount_;
	bool search_open_ = false;
	bool search_requested_ = false; // a search has been asked for in this visit; opening the screen alone does not search
	std::string query_;
	std::string request_query_;
	std::string request_platform_;
	lib::QuickSet quick_;
	lib::Provider provider_ = lib::Provider::TorBox;
	std::string request_provider_;
	bool started_ = false;
	bool have_reply_ = false;
	bool loading_ = false;
	std::string refresh_error_;
	std::string error_;
	sr::Reply reply_;
	uint64_t gen_ = 0;
	std::vector<const sr::Hit *> visible_;
	std::vector<lib::Provider> shown_providers_;
	std::unordered_set<std::string> pending_;
	bool want_rail_ = false;
	int matches_ = 0;
	bool grid_reset_ = false;
	bool focus_results_ = false;
	int cells_ = 0;
	int cell_ = 0;
	std::string focus_key_;
	Rect focus_rect_;
	Zone zone_ = Zone::Field;
	int chip_ = 0;
	bool provider_open_ = false;
	Presence provider_amount_;
	int provider_cursor_ = 0, provider_first_ = 0;
	hui::ui::SpringRect provider_highlight_;
};

// ---------- update ----------

void SearchSection::update(const SectionFrame &f) {
	const float dt = f.dt;
	const bool reduced = context_.reduced_motion;
	want_rail_ = false;
	if (f.snapshot.status.has()) {
		started_ = true;
		update_providers(f.snapshot);
		if (search_requested_ && request_provider_ != provider_id())
			start_fresh();
	}
	if (zone_ == Zone::Provider && !has_picker())
		zone_ = Zone::Field;
	if (zone_ == Zone::Cached && !cached_pill())
		zone_ = Zone::Quick;
	layout_controls();
	rebuild_visible();
	if (zone_ == Zone::Grid && !cells_)
		zone_ = Zone::Field;
	if (!f.focused || f.pad.nav != hui::Direction::none || search_open_)
		focus_results_ = false;
	if (focus_results_ && !loading_) {
		if (cells_)
			zone_ = Zone::Grid;
		focus_results_ = false;
	}

	if (cells_ > 0) {
		const Followed card = follow_card(cells_, cell_, focus_key_, [&](int i) { return visible_[static_cast<size_t>(i)]->hash; }, kGridMetrics);
		if (card.shift != 0.0f && scroll_.position.target > 0.0f) {
			scroll_.position.target = std::max(0.0f, scroll_.position.target + card.shift);
			scroll_.position.value = std::max(0.0f, scroll_.position.value + card.shift);
		}
		cell_ = std::clamp(card.cell, 0, cells_ - 1);
		focus_key_ = visible_[static_cast<size_t>(cell_)]->hash;
	} else {
		cell_ = 0;
		focus_key_.clear();
	}

	// The viewer also needs frames for its closing animation after Circle.
	viewer_.update(f);
	const bool panel_had_pad = !viewer_.visible() && panel_.input(f);   // a question that comes up now waits for the viewer
	if (f.focused && !viewer_.visible() && !panel_had_pad) {
		if (provider_open_)
			input_provider(f);
		else if (search_open_)
			input_keyboard(f);
		else
			input_grid(f);
	}

	open_added(f);

	if (grid_reset_) {
		grid_reset_ = false;
		cell_ = 0;
		focus_key_.clear();
	}
	if (cells_ > 0) {
		cell_ = std::clamp(cell_, 0, cells_ - 1);
		focus_key_ = visible_[static_cast<size_t>(cell_)]->hash;
	}

	// motion
	auto approach = [&](Presence &value, bool open) { value.step(open, dt, reduced); };
	approach(provider_amount_, provider_open_);
	if (provider_open_) {
		const Rect row = provider_row(provider_cursor_);
		provider_highlight_.target(row);
		provider_highlight_.update(dt);
		if (reduced)
			provider_highlight_.snap(row);
	}
	approach(search_amount_, search_open_);
	panel_.animate(f);
	if (search_open_ || search_amount_ > 0.02f) {
		keys_.style.reduced_motion = reduced;
		keys_.set_length(util::character_count(query_));
		keys_.set_active(search_open_);
		keys_.update(dt);
	}

	const float view_h_px = view_h();
	if (depth_.count() != cells_) {
		depth_.resize(cells_);
		if (cells_ > 0 && cell_ >= cells_)
			cell_ = cells_ - 1;
	}
	{
		const GridSpan near = visible_span(cells_, kGridMetrics, scroll_.offset(), view_h_px, 2.0f * (kCardH + kGapY));
		depth_.window(near.first, near.last);
	}
	const bool active = f.focused && !want_rail_ && !dialog_open();
	depth_.focus(active && zone_ == Zone::Grid && cells_ ? cell_ : -1);
	depth_.update(dt, reduced);
	controls_.focus(active ? focused_control() : -1);
	controls_.update(dt, reduced);

	if (cells_ > 0) {
		const float content = kGridMetrics.content_height(cells_);
		const float start = static_cast<float>(cell_ / 2) * (kCardH + kGapY);
		scroll_.reveal(start, start + kCardH, view_h_px, kFadeH + 8.0f, content);
	}
	scroll_.update(dt);
	if (reduced)
		scroll_.position.snap(scroll_.position.target);

	focus_rect_ = {};
	if (controls_.focused() >= 0)
		focus_rect_ = bounds_[controls_.focused()];
	else if (depth_.focused() >= 0) {
		const Rect c = cell_rect(cell_);
		const float y0 = std::max(c.y, grid_top()), y1 = std::min(c.y + c.h, kArea.y + kArea.h);
		focus_rect_ = {c.x, y0, c.w, std::max(y1 - y0, 0.0f)};
	}
	build_hints();
}

void SearchSection::input_keyboard(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	const hui::ui::Event ev = keys_.handle(pad, f.feedback);
	if (ev == hui::ui::Event::activated) {
		search_open_ = false;
		zone_ = Zone::Field;
		focus_results_ = true;
		reset_focus();
		if (search_requested_ || quick_.any() || !sr::request_query(query_, quick_).empty())
			start_fresh();
	}
}

void SearchSection::input_provider(const SectionFrame &f) {
	const int step = f.pad.nav == hui::Direction::up ? -1 : f.pad.nav == hui::Direction::down ? 1 : 0;
	const int last = static_cast<int>(shown_providers_.size()) - 1;
	const int next = std::clamp(provider_cursor_ + step, 0, last);
	if (next != provider_cursor_) {
		provider_cursor_ = next;
		provider_first_ = std::clamp(provider_first_, next - kMenuRows + 1, next);
		f.feedback.play(Cue::focus);
	}
	if (!f.pad.is_pressed(hui::Action::confirm))
		return;
	provider_open_ = false;
	f.feedback.play(Cue::select);
	const auto selected = shown_providers_[provider_cursor_];
	context_.prefs.search_provider = lib::provider_id(selected);
	if (selected == provider_)
		return;
	opening_.clear();
	to_open_.clear();
	provider_ = selected;
	if (search_requested_)
		start_fresh();
}

void SearchSection::input_grid(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	if (pad.is_pressed(Action::west)) {
		refresh(f.feedback);
		return;
	}
	if (pad.is_pressed(Action::north)) {
		if (zone_ == Zone::Grid && cells_)
			open_details(*visible_[cell_], f.feedback);
		else
			open_search(f.feedback);
		return;
	}

	if (zone_ != Zone::Grid || !cells_) {
		const int before = focused_control();
		switch (pad.nav) {
		case Direction::left:
			if (zone_ == Zone::Provider) {
				zone_ = Zone::Field;
			} else if (zone_ == Zone::Cached) {
				zone_ = Zone::Quick;
				chip_ = lib::kQuickCount - 1;
			} else if (zone_ == Zone::Quick && chip_ > 0) {
				--chip_;
			} else {
				want_rail_ = true;
			}
			break;
		case Direction::right:
			if (zone_ == Zone::Field && has_picker()) {
				zone_ = Zone::Provider;
			} else if (zone_ == Zone::Quick) {
				if (chip_ + 1 < lib::kQuickCount)
					++chip_;
				else if (cached_pill())
					zone_ = Zone::Cached;
			}
			break;
		case Direction::up:
			if (zone_ == Zone::Cached && has_picker())
				zone_ = Zone::Provider;
			else if (zone_ != Zone::Provider)
				zone_ = Zone::Field;
			break;
		case Direction::down:
			if (zone_ == Zone::Field)
				zone_ = Zone::Quick;
			else if (zone_ == Zone::Provider)
				zone_ = cached_pill() ? Zone::Cached : Zone::Quick;
			else if (cells_)
				zone_ = Zone::Grid;
			break;
		default: break;
		}
		if (focused_control() != before)
			f.feedback.play(Cue::focus);
		if (!pad.is_pressed(Action::confirm))
			return;
		switch (zone_) {
		case Zone::Field:
			open_search(f.feedback);
			break;
		case Zone::Provider: {
			const auto current = std::find(shown_providers_.begin(), shown_providers_.end(), provider_);
			provider_cursor_ = static_cast<int>(current - shown_providers_.begin());
			provider_first_ = std::max(0, provider_cursor_ - kMenuRows + 1);
			provider_highlight_.snap(provider_row(provider_cursor_));
			provider_open_ = true;
			f.feedback.play(Cue::modal_open);
			break;
		}
		case Zone::Cached:
			context_.prefs.search_cached_only = !context_.prefs.search_cached_only;
			rebuild_visible();
			reset_focus();
			f.feedback.play(Cue::select);
			break;
		case Zone::Quick:
			quick_.toggle(static_cast<lib::Quick>(chip_));
			reset_focus();
			f.feedback.play(Cue::select);
			if (!search_requested_ || sr::request_query(query_, quick_) != request_query_ ||
			    sr::request_platform(query_, quick_) != request_platform_)
				start_fresh();
			break;
		case Zone::Grid: break;
		}
		return;
	}

	int next = cell_;
	const int step_rows = ramp_.rows();
	ramp_.update(pad.is_held(Action::up) || pad.stick_y < -0.6f ? -1 : pad.is_held(Action::down) || pad.stick_y > 0.6f ? 1 : 0, f.dt);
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
		if (cell_ >= 2)
			next = move_rows(cell_, cells_, kGridMetrics, step_rows, -1);
		else {
			zone_ = Zone::Quick;
			f.feedback.play(Cue::focus);
		}
		break;
	default: break;
	}
	if (const int page = pages_.step(pad, f.dt)) {
		next = move_rows(cell_, cells_, kGridMetrics, rows_per_page(view_h(), kGridMetrics), page);
		if (next != cell_)
			f.feedback.play(Cue::tab);
	}
	if (next != cell_) {
		cell_ = next;
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm) && static_cast<size_t>(cell_) < visible_.size())
		choose(*visible_[static_cast<size_t>(cell_)], f.feedback);
}

void SearchSection::build_hints() {
	hints_.clear();
	keys_hints_.clear();
	if (provider_open_) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (search_open_) {
		keys_hints_.push_back({Button::cross, "Type"});
		keys_hints_.push_back({Button::square, "Delete"});
		keys_hints_.push_back({Button::triangle, "Space"});
		keys_hints_.push_back({Button::l2, "Shift / Symbols", Button::r2});
		return;
	}
	if (viewer_.is_open()) {
		for (const Hint &h : viewer_.hints())
			hints_.push_back(h);
		return;
	}
	if (panel_.is_open()) {
		for (const Hint &h : panel_.hints())
			hints_.push_back(h);
		return;
	}
	switch (zone_) {
	case Zone::Field: hints_.push_back({Button::cross, "Search"}); break;
	case Zone::Provider: hints_.push_back({Button::cross, "Choose provider"}); break;
	case Zone::Cached:
		hints_.push_back({Button::cross, cached_only_now() ? "Turn off" : "Turn on"});
		break;
	case Zone::Quick:
		hints_.push_back({Button::cross, quick_.has(static_cast<lib::Quick>(chip_)) ? "Turn off" : "Turn on"});
		break;
	case Zone::Grid:
		if (cells_ && !shown_providers_.empty() && !pending_.contains(visible_[cell_]->hash))
			hints_.push_back({Button::cross, action_label(*visible_[cell_])});
		break;
	}
	if (started_ && !loading_)
		hints_.push_back({Button::square, "Refresh"});
	const bool result = zone_ == Zone::Grid && cells_;
	if (zone_ != Zone::Field)
		hints_.push_back({Button::triangle, result ? "Details" : "Search"});
	if (result && kGridMetrics.content_height(cells_) > view_h())
		hints_.push_back({Button::l2, "Page", Button::r2});
}

const char *SearchSection::action_label(const sr::Hit &h) const {
	return sr::opens(h, provider_) ? "View files" : "Add to cloud";
}

// ---------- drawing ----------

float SearchSection::draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const {
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float w = font.measure(text, 24.0f) + 24.0f;
	chip_fill(list, {x, cy - 18.0f, w, 36.0f}, 18.0f, fg);
	hui::ui::text(list, font, text, x + w / 2.0f, baseline(cy, 24.0f), 24.0f, fg, Align::center);
	return w;
}

int SearchSection::focused_control() const {
	switch (zone_) {
	case Zone::Field: return kField;
	case Zone::Provider: return kProvider;
	case Zone::Quick: return kQuick + chip_;
	case Zone::Cached: return kCached;
	case Zone::Grid: return -1;
	}
	return -1;
}

void SearchSection::layout_controls() {
	const auto &font = context_.fonts.semibold;
	const float left = kArea.x + kInset, right = kArea.x + kArea.w - kInset;
	const float y = kArea.y + 8.0f;
	constexpr float picker_width = 332.0f;
	bounds_[kProvider] = {right - picker_width, y, picker_width, 64.0f};
	bounds_[kField] = {left, y, right - left - (has_picker() ? picker_width + 36.0f : 0.0f), 64.0f};
	float x = left;
	for (int i = 0; i < lib::kQuickCount; ++i) {
		const float w = font.measure(lib::quick_label(static_cast<lib::Quick>(i)), 24.0f) + 40.0f;
		bounds_[kQuick + i] = {x, y + 88.0f, w, 48.0f};
		x += w + 14.0f;
	}
	// Keep a gap beside the switch even when the label is at full focus scale.
	const float toggle_width = 16.0f + font.measure("Cached only", 24.0f) + 20.0f + 72.0f + 12.0f;
	bounds_[kCached] = {right - 214.0f - toggle_width, y + 86.0f, toggle_width, 52.0f};
}

Rect SearchSection::cell_rect(int index) const {
	return {kArea.x + kInset + static_cast<float>(index % 2) * (kCardW + kGapX),
	        grid_top() + static_cast<float>(index / 2) * kGridMetrics.pitch() - scroll_.offset(), kCardW, kCardH};
}

float focus_amount(const FocusDepth &depth, int i) {
	if (depth.focused() != i)
		return 0.0f;
	return std::clamp((depth.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f);
}

void SearchSection::draw_controls(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const auto &fonts = context_.fonts;
	Painter paint(d.list, fonts, context_.theme);
	const auto style = hui::ui::GlyphStyle::dark();
	{
		const Rect &r = bounds_[kField];
		DepthScope scope(d.list, r, controls_, kField);
		const float f = focus_amount(controls_, kField);
		d.list.bordered_rect(r, 18.0f, scope.tint(k.raised), 1.5f, k.line);
		light_surface(d.list, d.light, r, 18.0f);
		paint.focus_ring(r, 18.0f, f);
		draw_section_icon(d.list, fonts, SectionId::Search, r.x + 36.0f, r.cy(), 36.0f, mix(k.muted, k.accent, f));
		const auto &font = query_.empty() ? fonts.regular : fonts.semibold;
		const std::string label = query_.empty() ? kPlaceholder : query_;
		hui::ui::text(d.list, font, fitted(font, label, 28.0f, r.w - 136.0f), r.x + 70.0f, baseline(r.cy(), 28.0f),
		              28.0f, scope.tint(query_.empty() ? k.muted : k.text));
		if (!dialog_open() && (!d.focused || zone_ != Zone::Grid || !cells_))
			hui::ui::draw_button(d.list, fonts, style, Button::triangle, r.x + r.w - 54.0f, r.cy(), 36.0f);
	}

	auto chip = [&](int index, const char *label, bool on) {
		const Rect &r = bounds_[index];
		DepthScope scope(d.list, r, controls_, index);
		const float radius = r.h / 2.0f;
		if (on)
			d.list.rounded_rect(r, radius, scope.tint(k.accent));
		else
			d.list.bordered_rect(r, radius, scope.tint(k.raised.with_alpha(0.9f)), 1.5f, scope.tint(k.line));
		paint.focus_ring(r, radius, focus_amount(controls_, index));
		hui::ui::text(d.list, fonts.semibold, label, r.cx(), baseline(r.cy(), 24.0f), 24.0f,
		              scope.tint(on ? k.accent_text : k.text), Align::center);
	};
	if (has_picker()) {
		const Rect &r = bounds_[kProvider];
		DepthScope scope(d.list, r, controls_, kProvider);
		const float f = focus_amount(controls_, kProvider);
		d.list.bordered_rect(r, 18.0f, scope.tint(k.raised), 1.5f, k.line);
		light_surface(d.list, d.light, r, 18.0f);
		paint.focus_ring(r, 18.0f, f);
		draw_section_icon(d.list, fonts, lib::section_of(provider_), r.x + 38.0f, r.cy(), 36.0f, scope.tint(k.accent));
		const auto label = fitted(fonts.semibold, lib::provider_title(provider_), 26.0f, r.w - 132.0f);
		hui::ui::text(d.list, fonts.semibold, label, r.x + 72.0f, baseline(r.cy(), 26.0f), 26.0f, scope.tint(k.text));
		const float x = r.x + r.w - 36.0f, dy = provider_open_ ? -5.0f : 5.0f;
		const Color ink = scope.tint(mix(k.muted, k.accent, f));
		d.list.line(x - 10.0f, r.cy() - dy, x, r.cy() + dy, 3.5f, ink);
		d.list.line(x, r.cy() + dy, x + 10.0f, r.cy() - dy, 3.5f, ink);
	}
	for (int i = 0; i < lib::kQuickCount; ++i) {
		const auto filter = static_cast<lib::Quick>(i);
		chip(kQuick + i, lib::quick_label(filter), quick_.has(filter));
	}

	// The open menu covers the right side of the filter bar.
	if (provider_open_)
		return;
	const Rect &r = bounds_[kCached];
	if (cached_pill()) {
		DepthScope scope(d.list, r, controls_, kCached);
		paint.focus_ring(r, r.h / 2.0f, focus_amount(controls_, kCached));
		hui::ui::text(d.list, fonts.semibold, "Cached only", r.x + 16.0f, baseline(r.cy(), 24.0f), 24.0f, scope.tint(k.text));
		paint.toggle({r.x + r.w - 84.0f, r.cy() - 19.0f, 72.0f, 38.0f}, cached_only_now() ? 1.0f : 0.0f, {});
	} else if (started_) {
		const std::string note = shown_providers_.empty() ? "Sign in to add results" : std::string("No cache checks on ") + lib::provider_title(provider_);
		const Rect &last = bounds_[kCached - 1];
		const float room = r.x + r.w - last.x - last.w - 36.0f;
		hui::ui::text(d.list, fonts.regular, fitted(fonts.regular, note, 24.0f, room), r.x + r.w, baseline(r.cy(), 24.0f), 24.0f, k.muted, Align::right);
	}

	const Rect refresh{kArea.x + kArea.w - kInset - 184.0f, r.y, 184.0f, r.h};
	if (started_ && !loading_) {
		d.list.bordered_rect(refresh, 26.0f, k.raised.with_alpha(0.9f), 1.5f, k.line);
		hui::ui::draw_button(d.list, fonts, style, Button::square, refresh.x + 18.0f, r.cy(), 34.0f);
		hui::ui::text(d.list, fonts.semibold, "Refresh", refresh.x + 64.0f, baseline(r.cy(), 24.0f), 24.0f, k.text);
	} else if (loading_) {
		for (int i = 0; i < 3; ++i) {
			const float pulse = context_.reduced_motion ? 0.7f : 0.45f + 0.55f * hui::ui::breathe(d.time + i * 0.16f, 1.0f);
			d.list.circle(refresh.cx() + (i - 1) * 18.0f, refresh.cy(), 5.0f, k.accent.with_alpha(pulse));
		}
	}
}

void SearchSection::draw_status(const SectionDraw &d) const {
	if (!have_reply_)
		return;
	const Tokens &k = tokens();
	const auto &font = context_.fonts.regular;
	const float x = kArea.x + kInset, right = kArea.x + kArea.w - kInset;
	const float cy = grid_top() - 32.0f;
	std::string status;
	if (cells_) {
		status = std::to_string(cells_) + (cells_ == 1 ? " result" : " results");
		if (loading_) {
			status += kDot;
			status += "Refreshing…";
		} else if (reply_.generated_at > 0) {
			const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
			const int64_t seconds = std::max<int64_t>(0, now - reply_.generated_at);
			status += kDot;
			if (seconds >= 86400)
				status += "Updated " + lib::format_date(reply_.generated_at * 1000, false);
			else
				status += lib::updated_text(seconds * 1000);
		}
		hui::ui::text(d.list, font, status, x, baseline(cy, 24.0f), 24.0f, k.muted);
	}
	std::vector<std::string> warnings;
	if (!refresh_error_.empty())
		warnings.push_back("Refresh failed. " + refresh_error_);
	else
		for (const auto &[name, state] : reply_.sources)
			if (state != "ok" && state != "skipped")
				warnings.push_back(source_label(name) + " " + source_failure(state));
	if (warnings.empty())
		return;
	const float room = right - x - font.measure(status, 24.0f) - 32.0f;
	hui::ui::text(d.list, font, fitted(font, joined(warnings), 24.0f, room), right, baseline(cy, 24.0f), 24.0f, k.danger, Align::right);
}

void SearchSection::draw_card(const SectionDraw &d, const sr::Hit &h, int index, const Rect &c) const {
	const Tokens &k = tokens();
	const float f = focus_amount(depth_, index);
	DepthScope scope(d.list, c, depth_, index);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	if (scope.dim() > 0.0f)
		d.list.rounded_rect(c, context_.theme.radius_card, Color{0.0f, 0.0f, 0.0f, scope.dim()});
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, f);

	const auto &font = context_.fonts.semibold;
	const Rect tile{c.x + 24.0f, c.cy() - 48.0f, 100.0f, 96.0f};
	const std::string fmt = format_badge(h);
	const Color ink = scope.tint(mix(k.muted, k.accent, 0.35f + 0.65f * f));
	d.list.rounded_rect(tile, 20.0f, scope.tint(mix(k.raised, k.accent, 0.12f * f)));
	const float icon_y = tile.cy() - (fmt.empty() ? 0.0f : 15.0f);
	const sr::Shape shape = sr::shape_of(h);
	if (shape == sr::Shape::Package || fmt == "FFPKG" || fmt == "FPKG" || fmt == "PKG")
		draw_section_icon(d.list, context_.fonts, SectionId::Install, tile.cx(), icon_y, 46.0f, ink);
	else if (shape == sr::Shape::File)
		util::draw_file_glyph(d.list, tile.cx(), icon_y, ink);
	else
		util::draw_folder_glyph(d.list, tile.cx(), icon_y, ink);
	if (!fmt.empty())
		hui::ui::text(d.list, font, fitted(font, fmt, 24.0f, tile.w - 8.0f), tile.cx(), tile.cy() + 33.0f, 24.0f, ink, Align::center);

	const float tx = tile.x + tile.w + 20.0f, tw = c.x + c.w - 24.0f - tx;
	const auto lines = wrap_name(font, h.title, 28.0f, tw, 2);
	float ty = c.y + (lines.size() == 1 ? 50.0f : 36.0f);
	for (const std::string &line : lines) {
		hui::ui::text(d.list, font, line, tx, ty, 28.0f, scope.tint(k.text));
		ty += 31.0f;
	}
	std::vector<std::string> meta;
	if (h.size != lib::kUnknown)
		meta.push_back(format_bytes(h.size));
	if (h.seeders != lib::kUnknown)
		meta.push_back(std::to_string(h.seeders) + (h.seeders == 1 ? " seeder" : " seeders"));
	if (!h.date.empty())
		meta.push_back(h.date);
	else if (!h.age_text.empty())
		meta.push_back(h.age_text);
	const auto &regular = context_.fonts.regular;
	hui::ui::text(d.list, regular, fitted(regular, joined(meta), 24.0f, tw), tx, c.y + (lines.size() == 1 ? 89.0f : 100.0f), 24.0f, scope.tint(k.muted));

	const float cy = c.y + c.h - 34.0f;
	const bool busy = pending_.contains(h.hash);
	const std::string state = busy ? (h.hash == opening_ ? "Opening…" : "Adding…") : cache_label(h);
	const float badge_x = tx + tw - font.measure(state, 24.0f) - 24.0f;
	draw_chip(d.list, badge_x, cy, state, scope.tint(busy ? k.accent : cache_color(h)));
	float x = tx;
	const std::string tid = title_id_badge(h);
	if (!tid.empty())
		x += draw_chip(d.list, x, cy, tid, scope.tint(k.muted)) + 12.0f;
	const float room = badge_x - x - 12.0f;
	if (room > 36.0f) {
		const auto origin = origin_line(h);
		const auto source = regular.measure(origin, 24.0f) <= room || h.source.empty() ? origin : source_label(h.source);
		hui::ui::text(d.list, regular, fitted(regular, source, 24.0f, room), x, baseline(cy, 24.0f), 24.0f, scope.tint(k.muted));
	}
}

void SearchSection::draw_grid(const SectionDraw &d, float top) const {
	const float bottom = kArea.y + kArea.h;
	const float scroll = scroll_.offset();
	const float x0 = kArea.x - kInset, w = kArea.w + 2.0f * kInset;
	const int focused = depth_.focused();
	const int cells = std::min(cells_, static_cast<int>(visible_.size()));
	const GridSpan on_screen = visible_span(cells, kGridMetrics, scroll, bottom - top, kCardH + kGapY);
	auto draw_cards = [&](float y0, float y1) {
		d.list.push_clip({x0, y0, w, y1 - y0});
		for (int pass = 0; pass < 2; pass++) {
			for (int i = on_screen.first; i < on_screen.last; i++) {
				if ((i == focused) != (pass == 1))
					continue;
				const Rect c = cell_rect(i);
				if (c.y + c.h < y0 - 24.0f || c.y > y1 + 24.0f)
					continue;
				draw_card(d, *visible_[static_cast<size_t>(i)], i, c);
			}
		}
		d.list.pop_clip();
	};
	const float content_bottom = top + kGridMetrics.content_height(cells) - scroll;
	const bool fade_top = scroll > 0.5f;
	const bool fade_bottom = content_bottom > bottom + 0.5f;
	draw_cards(fade_top ? top : top - 12.0f, fade_bottom ? bottom : bottom + 6.0f);
	d.fade = EdgeFade{{x0, top, w, bottom - top}, kFadeH, fade_top, fade_bottom};
}

void SearchSection::draw_state(const SectionDraw &d, const std::string &headline, const std::string &body, bool warning) const {
	if (search_open_)
		return;
	const Tokens &k = tokens();
	// Inline under the filters, without a panel over the results area.
	const float cx = kArea.cx();
	const float icon_y = grid_top() + view_h() * 0.30f;
	const Color ink = warning ? k.danger : k.accent;
	d.list.circle(cx, icon_y, 50.0f, ink.with_alpha(0.12f));
	d.list.ring(cx, icon_y, 50.0f, 2.0f, ink.with_alpha(0.45f));
	if (warning)
		draw_warning_icon(d.list, cx, icon_y, 50.0f, ink);
	else
		draw_section_icon(d.list, context_.fonts, SectionId::Search, cx, icon_y, 54.0f, ink);
	hui::ui::text(d.list, context_.fonts.display, headline, cx, icon_y + 110.0f, 38.0f, k.text, Align::center);
	hui::ui::paragraph(d.list, context_.fonts.regular, body, cx, icon_y + 160.0f, 26.0f, 920.0f, 36.0f, k.muted, 3, Align::center);
}

Rect SearchSection::provider_panel() const {
	const Rect &button = bounds_[kProvider];
	const int count = std::min(kMenuRows, static_cast<int>(shown_providers_.size()));
	return {button.x, button.y + button.h + 14.0f, button.w, 32.0f + count * kRowHeight};
}

Rect SearchSection::provider_row(int index) const {
	const Rect panel = provider_panel();
	return {panel.x + 16.0f, panel.y + 16.0f + (index - provider_first_) * kRowHeight, panel.w - 32.0f, kRowHeight};
}

void SearchSection::draw_provider_menu(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(provider_amount_);
	DrawList &list = d.overlay;
	const Rect panel = provider_panel();
	util::push_panel(list, panel, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, panel);
	util::panel_content(list, a);
	const Rect pill = provider_highlight_.value();
	list.shadow({pill.x, pill.y + 4.0f, pill.w, pill.h}, 16.0f, 16.0f, k.accent.with_alpha(0.25f));
	list.rounded_rect(pill, 16.0f, k.accent);
	const int count = static_cast<int>(shown_providers_.size());
	for (int i = provider_first_; i < std::min(count, provider_first_ + kMenuRows); ++i) {
		const Rect row = provider_row(i);
		const auto p = shown_providers_[i];
		const float under = util::smooth01(1.0f - std::fabs(pill.cy() - row.cy()) / 60.0f);
		const auto label = fitted(context_.fonts.semibold, lib::provider_title(p), 26.0f, row.w - 88.0f);
		hui::ui::text(list, context_.fonts.semibold, label, row.x + 24.0f, baseline(row.cy(), 26.0f), 26.0f,
		              mix(k.text, k.accent_text, under));
		if (p == provider_) {
			const float x = row.x + row.w - 36.0f, y = row.cy();
			const Color ink = under > 0.5f ? k.accent_text : k.accent;
			list.line(x - 11.0f, y, x - 3.0f, y + 8.0f, 4.0f, ink);
			list.line(x - 3.0f, y + 8.0f, x + 12.0f, y - 9.0f, 4.0f, ink);
		}
	}
	if (count > kMenuRows) {
		const float step = kMenuRows * kRowHeight / count;
		list.rounded_rect({panel.x + panel.w - 10.0f, panel.y + 16.0f + provider_first_ * step, 4.0f, kMenuRows * step}, 2.0f, k.accent);
	}
	list.pop_transform();
	list.pop_opacity();
}

void SearchSection::draw_search(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(search_amount_);
	DrawList &list = d.overlay;
	const Rect P = search_panel();
	util::push_panel(list, P, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, P, 1.0f);
	util::panel_content(list, a);
	const Rect field{P.x + 28.0f, P.y + 24.0f, P.w - 56.0f, 60.0f};
	const bool caret = search_open_ && (context_.reduced_motion || std::fmod(d.time, 1.0f) < 0.6f);
	// Show the end of long edits beside the caret. Painter::field draws the value itself.
	std::string edit = query_;
	while (!edit.empty() && context_.fonts.regular.measure(edit, 24.0f) > field.w - 50.0f) {
		size_t next = 1;
		while (next < edit.size() && (static_cast<unsigned char>(edit[next]) & 0xC0) == 0x80)
			++next;
		edit.erase(0, next);
	}
	paint.field(field, edit, caret && !edit.empty(), hui::ui::Look{search_open_ ? 1.0f : 0.0f, 0.0f, false});
	if (query_.empty())
		hui::ui::text(list, context_.fonts.regular, kPlaceholder, field.x + 22.0f, baseline(field.cy(), 26.0f), 26.0f, k.muted);
	hui::ui::Canvas canvas{list, context_.fonts, d.glass_texture, d.time};
	keys_.draw(canvas);
	list.pop_transform();
	list.pop_opacity();
}

void SearchSection::draw(const SectionDraw &d) const {
	const float overlay = std::max({util::shown(search_amount_), viewer_.shown(), panel_.under()});
	d.list.push_opacity(1.0f - util::kUnderFade * overlay);
	draw_controls(d);
	draw_status(d);
	if (cells_ > 0) {
		draw_grid(d, grid_top());
	} else if (loading_) {
		draw_state(d, "Searching…", searching_text(), false);
	} else if (!error_.empty() && !have_reply_) {
		draw_state(d, "Search is unavailable", error_, true);
	} else if (have_reply_ && reply_.hits.empty() &&
	           std::any_of(reply_.sources.begin(), reply_.sources.end(), [](const auto &s) { return s.second != "skipped"; }) &&
	           std::none_of(reply_.sources.begin(), reply_.sources.end(), [](const auto &s) { return s.second == "ok"; })) {
		draw_state(d, "Sources unavailable", "Try refreshing in a moment.", true);
	} else if (have_reply_ && matches_ > 0 && cached_only_now()) {
		const std::string count = std::to_string(matches_) + (matches_ == 1 ? " match" : " matches");
		draw_state(d, "No cached results", "Turn off Cached only to see " + count + ".", false);
	} else if (have_reply_) {
		draw_state(d, "No matches", quick_.any() ? "Try a different name or turn off a filter." : "Try another game name or title ID.", false);
	} else {
		draw_state(d, "Find a game", "Enter a name or choose a quick filter to start searching.", false);
	}
	d.list.pop_opacity();
	if (provider_amount_ > 0.005f)
		draw_provider_menu(d);
	if (search_amount_ > 0.005f)
		draw_search(d);
	panel_.draw(d);
	viewer_.draw(d);
}

} // namespace

std::unique_ptr<Section> make_search_section(SectionContext &context, std::shared_ptr<LibraryShared> library) {
	return std::make_unique<SearchSection>(context, std::move(library));
}

} // namespace dm::ui
