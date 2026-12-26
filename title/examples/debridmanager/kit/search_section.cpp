#include "search_section.hpp"

#include "../core/grid_nav.hpp"
#include "../core/search.hpp"
#include "core/held_step.hpp"
#include "depth.hpp"
#include "icons.hpp"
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
constexpr float kHeaderH = 92.0f;
constexpr float kSearchBoxH = 56.0f;
constexpr float kFadeH = 48.0f;
constexpr float kBannerH = 44.0f;
constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};
const GridMetrics kGridMetrics{2, kCardH, kGapY};
const char *const kDot = "  \xC2\xB7  ";

float baseline(float cy, float size) { return cy + size * 0.36f; }

std::string fitted(const hui::ui::FontRef &font, const std::string &text, float size, float width) { return font.font->fit(text, size, width); }

std::string lower(std::string_view s) {
	std::string out;
	for (char c : s)
		out += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
	return out;
}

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
	while (i < text.size()) {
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
	const std::string text = lower(sr::hit_text(h));
	auto has = [&](const char *needle) { return text.find(needle) != std::string::npos; };
	if (has("ffpfsc"))
		return "FFPFSC";
	if (has("ffpkg"))
		return "FFPKG";
	if (has(".pkg"))
		return "PKG";
	if (has("exfat"))
		return "EXFAT";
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
	explicit SearchSection(SectionContext &context)
	    : context_(context), viewer_(context) {
		keys_.style.theme = keyboard_theme(context_.theme);
		keys_.style.bindings = hui::ui::KeyboardBindings::standard();
		keys_.style.panel = false;
		keys_.style.exits.up = true;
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
		search_open_ = false;
		started_ = false;
		have_reply_ = false;
		reply_ = sr::Reply{};
		error_.clear();
		refresh_error_.clear();
		loading_ = false;
		busy_hash_.clear();
		quick_ = lib::QuickSet{};
		provider_user_chosen_ = false;
		if (!context_.prefs.search_provider.empty()) {
			for (int i = 0; i < lib::kProviderCount; i++) {
				const lib::Provider p = static_cast<lib::Provider>(i);
				if (lib::provider_id(p) == context_.prefs.search_provider)
					provider_ = p;
			}
		} else {
			lib::Provider inherit = provider_;
			if (lib::provider_of(context_.navigation.provider, inherit))
				provider_ = inherit;
		}
		reset_focus();
		row_ = 0;
		cached_focus_ = false;
		request_query_.clear();
		request_platform_.clear();
		search_requested_ = false;
		was_focused_ = false;
	}

	void leave() override {
		viewer_.close();
		search_open_ = false;
		loading_ = false;
		if (gen_)
			gen_++;   // answers in flight belong to this visit
	}

	bool focusable() const override { return true; }

	bool dialog_open() const override {
		return search_open_ || search_amount_ > 0.02f || viewer_.visible();
	}

	bool wants_rail() const override { return want_rail_; }
	std::span<const Hint> hints(bool focused) const override {
		(void)focused;
		return search_open_ ? keys_hints() : hints_;
	}
	Rect focus_rect() const override { return focus_rect_; }

	bool back() override {
		if (viewer_.is_open())
			return viewer_.back();
		if (search_open_) {
			search_open_ = false;
			if (search_requested_ || !sr::request_query(query_, quick_).empty() || !sr::request_platform(query_, quick_).empty())
				start_fresh();
			return true;
		}
		return false;
	}

	RailFacts rail_facts() const override {
		RailFacts facts;
		facts.search_screen = started_ && !dialog_open();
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

	std::vector<std::string> menu_actions() const override { return {"Go to top", "Refresh search"}; }
	void run_menu_action(int index, hui::ui::Feedback &fb) override {
		if (index == 0) {
			reset_focus();
			scroll_.position.snap(0.0f);
		} else if (index == 1) {
			refresh(fb);
		}
	}

	void update(const SectionFrame &f) override;
	void draw(const SectionDraw &d) const override;

private:
	std::span<const Hint> keys_hints() const { return keys_hints_; }

	void choose_provider(const Snapshot &snapshot) {
		const std::vector<lib::Provider> on = signed_in_providers(snapshot);
		if (on.empty())
			return;
		for (lib::Provider p : on)
			if (p == provider_ && provider_user_chosen_)
				return;
		for (lib::Provider p : on)
			if (lib::provider_id(p) == context_.prefs.search_provider) {
				provider_ = p;
				return;
			}
		for (lib::Provider p : on)
			if (p == provider_) {
				return;
			}
		provider_ = on.front();
	}

	std::string search_target() const {
		if (!request_query_.empty())
			return "\"" + request_query_ + "\"";
		return request_platform_ == "ps4" ? std::string("PS4 PKG") : std::string("PS5 games");
	}

	std::string searching_text() const {
		if (request_query_.empty())
			return "Searching Knaben for " + search_target() + "\xE2\x80\xA6";
		return "Searching Knaben and BTDigg for " + search_target() + "\xE2\x80\xA6";
	}

	void start_search(bool fresh) {
		if (!started_)
			return;
		const uint64_t id = ++gen_;
		search_requested_ = true;
		loading_ = true;
		request_query_ = sr::request_query(query_, quick_);
		request_platform_ = sr::request_platform(query_, quick_);
		const std::string provider = signed_in_providers_valid_ ? lib::provider_id(provider_) : "";
		context_.results.submit(api::search(request_query_, request_platform_, provider, fresh),
		                        [this, id, fresh](const ActionResult &result) { on_search(id, fresh, result); });
	}

	void start_fresh() {
		refresh_error_.clear();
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

	bool cached_pill() const { return sr::probeable(provider_); }
	bool cached_only_now() const { return cached_pill() && context_.prefs.search_cached_only; }

	void rebuild_visible() {
		visible_.clear();
		for (const sr::Hit &h : reply_.hits)
			if (sr::hit_matches(h, query_, quick_))
				visible_.push_back(&h);
		sr::arrange(visible_, cached_only_now());
	}

	void request_action(const sr::Hit &h, hui::ui::Feedback &fb) {
		if (busy_hash_ == h.hash)
			return;
		std::string action = "add";
		if (sr::probeable(provider_) && h.cached == sr::Cache::Cached && h.checked)
			action = sr::installable(h) ? "install" : "download";
		const std::string provider_id = lib::provider_id(provider_);
		const bool cached = h.cached == sr::Cache::Cached && h.checked;
		busy_hash_ = h.hash;
		const std::string action_copy = action;
		const lib::Provider p = provider_;
		const std::string title = h.title;
		context_.results.submit(api::search_add(provider_id, h.hash, h.magnet, h.title, cached, action),
		                        [this, action_copy, p, title](const ActionResult &res) {
			                        const Reply &r = res.reply;
			                        if (r.ok || r.json["added"].as_bool()) {
				                        std::string msg;
				                        const char *pt = lib::provider_title(p);
				                        if (p == lib::Provider::RealDebrid)
					                        msg = "Added to Real-Debrid";
				                        else if (action_copy == "install")
					                        msg = std::string("Installing from ") + pt;
				                        else if (action_copy == "download")
					                        msg = std::string("Downloading from ") + pt;
				                        else
					                        msg = std::string("Added to ") + pt;
				                        context_.toasts.push(msg, r.ok ? ToastKind::Success : ToastKind::Error, 3.0f);
			                        } else {
				                        context_.toasts.push(r.error.empty() ? "Could not add it to your account." : r.error, ToastKind::Error, 4.0f);
			                        }
			                        busy_hash_.clear();
			                        (void)title;
		                        });
		fb.play(Cue::launch);
	}

	void open_details(const sr::Hit &h, hui::ui::Feedback &fb) {
		std::vector<std::string> lines;
		for (const std::string &line : wrap_name(context_.fonts.semibold, h.title, 28.0f, 1000.0f, 4))
			lines.push_back(line);
		lines.push_back("");
		lines.push_back("Hash: " + h.hash);
		lines.push_back(h.size != lib::kUnknown ? "Size: " + format_bytes(h.size) : std::string("Size: unknown"));
		if (h.seeders != lib::kUnknown)
			lines.push_back("Seeders: " + std::to_string(h.seeders));
		if (!h.date.empty())
			lines.push_back("Date: " + h.date);
		else if (!h.age_text.empty())
			lines.push_back("Date: " + h.age_text);
		lines.push_back("Source: " + origin_line(h));
		if (!h.details.empty())
			lines.push_back("Details: " + h.details);
		viewer_.open("Details", lines, 26.0f);
		fb.play(Cue::modal_open);
	}

	void input_grid(const SectionFrame &f);
	void input_keyboard(const SectionFrame &f);
	void build_hints();
	const char *action_label(const sr::Hit &h) const;
	float focus_amount(int i) const;
	float banners_height() const;
	float grid_top() const { return kArea.y + kHeaderH + kSearchBoxH + 122.0f + banners_height(); }
	float view_h() const { return kArea.y + kArea.h - grid_top(); }

	void draw_header(const SectionDraw &d) const;
	void draw_search_box(const SectionDraw &d) const;
	void draw_provider_row(const SectionDraw &d) const;
	void draw_quick_row(const SectionDraw &d) const;
	void draw_banners(const SectionDraw &d, float top) const;
	void draw_grid(const SectionDraw &d, float top) const;
	void draw_card(const SectionDraw &d, const sr::Hit &h, int index, const Rect &c) const;
	void draw_state(const SectionDraw &d, const std::string &headline, const std::string &body, bool warning) const;
	void draw_search(const SectionDraw &d) const;
	float draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const;
	void draw_pill(const SectionDraw &d, Button glyph, const std::string &text, float right, float cy, float *left) const;
	void draw_pills(const SectionDraw &d) const;

	SectionContext &context_;
	TextViewer viewer_;
	hui::ui::Keyboard keys_;
	std::vector<Hint> keys_hints_;
	std::vector<Hint> hints_;
	hui::ui::Scroller scroll_;
	hui::HeldStep pages_;
	HoldRamp ramp_;
	FocusDepth depth_;
	FocusDepth chip_depth_;
	Presence search_amount_;
	bool search_open_ = false;
	bool search_requested_ = false; // a search has been asked for in this visit; opening the screen alone does not search
	std::string query_;
	std::string request_query_;
	std::string request_platform_;
	lib::QuickSet quick_;
	lib::Provider provider_ = lib::Provider::TorBox;
	bool provider_user_chosen_ = false;
	bool signed_in_providers_valid_ = false;
	bool started_ = false;
	bool have_reply_ = false;
	bool loading_ = false;
	std::string refresh_error_;
	std::string error_;
	sr::Reply reply_;
	uint64_t gen_ = 0;
	std::vector<const sr::Hit *> visible_;
	std::vector<lib::Provider> shown_providers_;
	std::string busy_hash_;
	bool want_rail_ = false;
	bool was_focused_ = false;
	bool grid_reset_ = false;
	int cells_ = 0;
	int cell_ = 0;
	std::string focus_key_, last_focus_;
	Rect focus_rect_;
	float time_ = 0.0f;
	float focus_age_ = 0.0f;
	int row_ = 0;   // 0 grid, 1 quick chips, 2 provider chips / cached pill, 3 search field
	int chip_ = 0;
	int prov_ = 0;
	bool cached_focus_ = false;
};

// ---------- update ----------

void SearchSection::update(const SectionFrame &f) {
	const float dt = f.dt;
	const bool reduced = context_.reduced_motion;
	time_ += dt;
	want_rail_ = false;
	const bool status_known = f.snapshot.status.has();
	shown_providers_ = signed_in_providers(f.snapshot);
	signed_in_providers_valid_ = status_known;
	if (status_known) {
		if (!started_) {
			provider_user_chosen_ = false;
			choose_provider(f.snapshot);
			started_ = true;
		} else {
			choose_provider(f.snapshot);
		}
	}
	shown_providers_ = signed_in_providers(f.snapshot);

	rebuild_visible();
	cells_ = static_cast<int>(visible_.size());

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

	// details viewer takes the pad while open
	if (viewer_.is_open() && f.focused)
		viewer_.update(f);

	if (f.focused && !viewer_.is_open()) {
		if (search_open_) {
			input_keyboard(f);
		} else {
			input_grid(f);
		}
	}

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
	approach(search_amount_, search_open_);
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
	depth_.focus(f.focused && row_ == 0 && cells_ > 0 && !search_open_ && !viewer_.visible() ? cell_ : -1);
	depth_.update(dt, reduced);
	if (chip_depth_.count() != lib::kQuickCount)
		chip_depth_.resize(lib::kQuickCount);
	chip_depth_.focus(f.focused && row_ == 1 && !search_open_ && !viewer_.visible() ? chip_ : -1);
	chip_depth_.update(dt, reduced);

	if (cells_ > 0) {
		const float content = kGridMetrics.content_height(cells_);
		const float start = static_cast<float>(cell_ / 2) * (kCardH + kGapY);
		scroll_.reveal(start, start + kCardH, view_h_px, kFadeH + 8.0f, content);
	}
	scroll_.update(dt);
	if (reduced)
		scroll_.position.snap(scroll_.position.target);

	if (focus_key_ != last_focus_) {
		last_focus_ = focus_key_;
		focus_age_ = 0.0f;
	}
	focus_age_ += dt;

	focus_rect_ = {};
	if (f.focused && row_ == 0 && cells_ > 0 && !search_open_) {
		const Rect c{kArea.x + (kArea.w - 2.0f * kCardW - kGapX) / 2.0f + static_cast<float>(cell_ % 2) * (kCardW + kGapX),
		             grid_top() + static_cast<float>(cell_ / 2) * (kCardH + kGapY) - scroll_.offset(), kCardW, kCardH};
		const float y0 = std::max(c.y, kArea.y), y1 = std::min(c.y + c.h, kArea.y + kArea.h);
		focus_rect_ = {c.x, y0, c.w, std::max(y1 - y0, 0.0f)};
	}
	build_hints();
}

void SearchSection::input_keyboard(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	const hui::ui::Event ev = keys_.handle(pad, f.feedback);
	if (ev == hui::ui::Event::activated) {
		search_open_ = false;
		row_ = 0;
		reset_focus();
		if (search_requested_ || !sr::request_query(query_, quick_).empty() || !sr::request_platform(query_, quick_).empty())
			start_fresh();
	}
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
		open_search(f.feedback);
		return;
	}
	if (row_ == 3) {
		if (pad.nav == Direction::down) {
			row_ = 2;
			cached_focus_ = false;
			f.feedback.play(Cue::focus);
		} else if (pad.is_pressed(Action::confirm)) {
			open_search(f.feedback);
		}
		return;
	}
	if (row_ == 2) {
		// provider chips on the left (when more than one account is signed in), Cached only pill on the right
		const int n = shown_providers_.size() >= 2 ? static_cast<int>(shown_providers_.size()) : 0;
		const bool pill = cached_pill();
		if (!pill)
			cached_focus_ = false;
		if (pad.nav == Direction::up) {
			row_ = 3;
			cached_focus_ = false;
			f.feedback.play(Cue::focus);
			return;
		}
		if (cached_focus_) {
			if (pad.nav == Direction::left) {
				cached_focus_ = false;
				prov_ = std::max(n - 1, 0);
				f.feedback.play(Cue::focus);
			}
		} else if (n > 0) {
			prov_ = std::clamp(prov_, 0, n - 1);
			if (pad.nav == Direction::left) {
				if (prov_ > 0) {
					prov_--;
					f.feedback.play(Cue::focus);
				}
			} else if (pad.nav == Direction::right) {
				if (prov_ + 1 < n) {
					prov_++;
					f.feedback.play(Cue::focus);
				} else if (pill) {
					cached_focus_ = true;
					f.feedback.play(Cue::focus);
				}
			}
		} else if (pill && pad.nav == Direction::right) {
			cached_focus_ = true;
			f.feedback.play(Cue::focus);
		}
		if (pad.nav == Direction::down) {
			row_ = 1;
			f.feedback.play(Cue::focus);
		}
		if (pad.is_pressed(Action::confirm)) {
			if (cached_focus_ && pill) {
				context_.prefs.search_cached_only = !context_.prefs.search_cached_only;
				f.feedback.play(Cue::select);
			} else if (n > 0) {
				const lib::Provider next = shown_providers_[static_cast<size_t>(std::clamp(prov_, 0, n - 1))];
				if (next != provider_) {
					provider_ = next;
					provider_user_chosen_ = true;
					context_.prefs.search_provider = lib::provider_id(next);
					reset_focus();
					f.feedback.play(Cue::select);
					if (search_requested_)
						start_search(true);
				}
			}
		}
		return;
	}
	if (row_ == 1) {
		if (pad.nav == Direction::left) {
			if (chip_ > 0) {
				chip_--;
				f.feedback.play(Cue::focus);
			}
		} else if (pad.nav == Direction::right) {
			if (chip_ + 1 < lib::kQuickCount) {
				chip_++;
				f.feedback.play(Cue::focus);
			}
		} else if (pad.nav == Direction::up) {
			row_ = 2;
			cached_focus_ = false;
			f.feedback.play(Cue::focus);
		} else if (pad.nav == Direction::down) {
			if (cells_ > 0) {
				row_ = 0;
				f.feedback.play(Cue::focus);
			}
		}
		if (pad.is_pressed(Action::confirm)) {
			quick_.toggle(static_cast<lib::Quick>(chip_));
			reset_focus();
			f.feedback.play(Cue::select);
			if (started_) {
				const std::string next_query = sr::request_query(query_, quick_);
				const std::string next_platform = sr::request_platform(query_, quick_);
				if (!search_requested_ || next_query != request_query_ || next_platform != request_platform_) {
					request_query_ = next_query;
					request_platform_ = next_platform;
					start_search(true);
				}
			}
		}
		return;
	}
	// grid
	if (cells_ == 0) {
		if (pad.nav == Direction::up) {
			row_ = 1;
			f.feedback.play(Cue::focus);
		} else if (pad.nav == Direction::left) {
			want_rail_ = true;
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
			row_ = 1;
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
		request_action(*visible_[static_cast<size_t>(cell_)], f.feedback);
	else if (pad.is_pressed(Action::north) && static_cast<size_t>(cell_) < visible_.size())
		open_details(*visible_[static_cast<size_t>(cell_)], f.feedback);
}

void SearchSection::build_hints() {
	hints_.clear();
	keys_hints_.clear();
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
	if (row_ == 3) {
		hints_.push_back({Button::cross, "Search"});
		hints_.push_back({Button::square, "Refresh"});
		return;
	}
	if (row_ == 2 && cached_focus_) {
		hints_.push_back({Button::cross, context_.prefs.search_cached_only ? "Turn off" : "Turn on"});
		return;
	}
	if (row_ == 1) {
		hints_.push_back({Button::cross, quick_.has(static_cast<lib::Quick>(std::clamp(chip_, 0, lib::kQuickCount - 1))) ? "Turn off" : "Turn on"});
		return;
	}
	if (row_ == 0 && cells_ > 0 && static_cast<size_t>(cell_) < visible_.size()) {
		hints_.push_back({Button::cross, action_label(*visible_[static_cast<size_t>(cell_)])});
		hints_.push_back({Button::triangle, "Details"});
	}
	hints_.push_back({Button::square, "Refresh"});
	hints_.push_back({Button::triangle, "Search"});
}

float SearchSection::banners_height() const {
	float h = 0.0f;
	for (const auto &src : reply_.sources)
		if (src.second != "ok" && src.second != "skipped")
			h += kBannerH + 8.0f;
	return h;
}

float SearchSection::focus_amount(int i) const {
	if (depth_.focused() < 0)
		return 0.0f;
	return std::clamp((depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f);
}

const char *SearchSection::action_label(const sr::Hit &h) const {
	if (sr::probeable(provider_) && h.cached == sr::Cache::Cached && h.checked)
		return sr::installable(h) ? "Install" : "Download";
	return "Add to cloud";
}

// ---------- drawing ----------

float SearchSection::draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const {
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float w = font.measure(text, 22.0f) + 26.0f;
	chip_fill(list, {x, cy - 16.0f, w, 32.0f}, 16.0f, fg);
	hui::ui::text(list, font, text, x + w / 2.0f, baseline(cy, 22.0f), 22.0f, fg, Align::center);
	return w;
}

void SearchSection::draw_pill(const SectionDraw &d, Button glyph, const std::string &text, float right, float cy, float *left) const {
	const Tokens &k = tokens();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float gsize = 34.0f;
	const float gw = hui::ui::button_width(glyph, gsize);
	const float w = 18.0f + gw + 12.0f + font.measure(text, 24.0f) + 22.0f;
	const Rect r{right - w, cy - 26.0f, w, 52.0f};
	d.list.bordered_rect(r, 26.0f, k.raised.with_alpha(0.9f), 1.5f, k.line);
	hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
	hui::ui::draw_button(d.list, context_.fonts, style, glyph, r.x + 18.0f, cy, gsize);
	hui::ui::text(d.list, font, text, r.x + 18.0f + gw + 12.0f, baseline(cy, 24.0f), 24.0f, k.text);
	*left = r.x;
}

void SearchSection::draw_pills(const SectionDraw &d) const {
	float left = kArea.x + kArea.w;
	draw_pill(d, Button::square, "Refresh", kArea.x + kArea.w, kArea.y + 30.0f, &left);
	float l2 = left;
	draw_pill(d, Button::triangle, "Search", left - 14.0f, kArea.y + 30.0f, &l2);
}

void SearchSection::draw_header(const SectionDraw &d) const {
	const Tokens &k = tokens();
	hui::ui::text(d.list, context_.fonts.display, "Search", kArea.x, kArea.y + 42.0f, 38.0f, k.text);
	draw_pills(d);
	std::string status;
	if (loading_) {
		status = searching_text();
	} else if (!error_.empty() && !have_reply_) {
		status = error_;
	} else if (!refresh_error_.empty()) {
		status = refresh_error_;
	} else if (provider_ == lib::Provider::RealDebrid) {
		status = "Real-Debrid does not check cache";
	}
	if (status.empty() && have_reply_) {
		if (reply_.generated_at > 0) {
			const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			const int64_t age_ms = std::max<int64_t>(0, static_cast<int64_t>(now) - reply_.generated_at * 1000);
			status = (reply_.cached_from_cache ? "Saved results \xC2\xB7 updated " : "Updated ") + lower(lib::updated_text(age_ms));
		} else {
			status = "\xC2\x80";
			status.clear();
		}
	}
	if (!status.empty())
		hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, status, 24.0f, kArea.w - 380.0f), kArea.x, kArea.y + 76.0f, 24.0f, k.muted);
}

void SearchSection::draw_search_box(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const Rect box{kArea.x, kArea.y + kHeaderH, kArea.w, kSearchBoxH};
	Painter paint(d.list, context_.fonts, context_.theme);
	const bool focused = row_ == 3 && !search_open_;
	paint.field(box, query_, false, hui::ui::Look{focused ? 1.0f : 0.0f, 0.0f, false});
	if (query_.empty())
		hui::ui::text(d.list, context_.fonts.regular, "Search games, releases, title IDs", box.x + 24.0f,
		              baseline(box.cy(), 26.0f), 26.0f, k.muted);
	else
		hui::ui::text(d.list, context_.fonts.semibold, fitted(context_.fonts.semibold, query_, 26.0f, box.w - 48.0f),
		              box.x + 24.0f, baseline(box.cy(), 26.0f), 26.0f, k.text);
}

void SearchSection::draw_provider_row(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float cy = kArea.y + kHeaderH + kSearchBoxH + 28.0f;
	float x = kArea.x;
	const bool any_signed = !shown_providers_.empty();
	for (size_t i = 0; shown_providers_.size() >= 2 && i < shown_providers_.size(); i++) {
		const lib::Provider p = shown_providers_[i];
		const bool on = p == provider_;
		const bool focus = row_ == 2 && !cached_focus_ && static_cast<int>(i) == std::clamp(prov_, 0, static_cast<int>(shown_providers_.size()) - 1);
		const std::string label = lib::provider_title(p);
		const float w = font.measure(label, 24.0f) + 48.0f;
		const Rect r{x, cy - 24.0f, w, 48.0f};
		if (on)
			d.list.rounded_rect(r, 24.0f, k.accent);
		else
			d.list.bordered_rect(r, 24.0f, k.raised.with_alpha(0.9f), 1.5f, k.line);
		if (focus)
			d.list.bordered_rect(r, 24.0f, Color{0, 0, 0, 0}, 2.5f, k.accent);
		hui::ui::text(d.list, font, label, r.cx(), baseline(r.cy(), 24.0f), 24.0f, on ? k.accent_text : k.text, Align::center);
		x += w + 10.0f;
	}
	if (!any_signed)
		hui::ui::text(d.list, context_.fonts.regular, "Sign in to TorBox, Real-Debrid or Premiumize to check cache.", x, baseline(cy, 22.0f), 22.0f, k.muted);
	// Cached only pill on the right, for TorBox and Premiumize
	if (cached_pill()) {
		const std::string label = std::string("Cached only: ") + (context_.prefs.search_cached_only ? "On" : "Off");
		const float w = font.measure(label, 22.0f) + 44.0f;
		const Rect r{kArea.x + kArea.w - w, cy - 22.0f, w, 44.0f};
		const bool on = context_.prefs.search_cached_only;
		if (on)
			d.list.rounded_rect(r, 22.0f, k.accent);
		else
			d.list.bordered_rect(r, 22.0f, k.raised.with_alpha(0.9f), 1.5f, k.line);
		if (row_ == 2 && cached_focus_)
			d.list.bordered_rect(r, 22.0f, Color{0, 0, 0, 0}, 2.5f, k.accent);
		hui::ui::text(d.list, font, label, r.cx(), baseline(r.cy(), 22.0f), 22.0f, on ? k.accent_text : k.text, Align::center);
	}
}

void SearchSection::draw_quick_row(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float cy = kArea.y + kHeaderH + kSearchBoxH + 82.0f;
	const float size = 22.0f, h = 44.0f, pad = 18.0f, gap = 8.0f;
	float x = kArea.x;
	for (int i = 0; i < lib::kQuickCount; i++) {
		const std::string label = lib::quick_label(static_cast<lib::Quick>(i));
		const float w = font.measure(label, size) + 2.0f * pad;
		const Rect r{x, cy - h / 2.0f, w, h};
		const bool on = quick_.has(static_cast<lib::Quick>(i));
		const bool focus = row_ == 1 && chip_ == i;
		DepthScope scope(d.list, r, chip_depth_, i);
		if (on)
			d.list.rounded_rect(r, h / 2.0f, scope.tint(k.accent));
		else
			d.list.bordered_rect(r, h / 2.0f, scope.tint(k.raised.with_alpha(0.9f)), 1.5f, scope.tint(k.line));
		if (focus)
			d.list.bordered_rect(r, h / 2.0f, Color{0, 0, 0, 0}, 2.5f, k.accent);
		hui::ui::text(d.list, font, label, r.cx(), baseline(r.cy(), size), size, scope.tint(on ? k.accent_text : k.text), Align::center);
		x += w + gap;
	}
}

void SearchSection::draw_banners(const SectionDraw &d, float top) const {
	const Tokens &k = tokens();
	float y = top;
	for (const auto &src : reply_.sources) {
		if (src.second == "ok" || src.second == "skipped")
			continue;
		const Rect r{kArea.x, y, kArea.w, kBannerH};
		d.list.bordered_rect(r, 14.0f, k.danger.with_alpha(0.10f), 1.5f, k.danger.with_alpha(0.5f));
		const std::string text = source_label(src.first) + " " + source_failure(src.second) + ". Results from the other source are shown.";
		hui::ui::text(d.list, context_.fonts.semibold, fitted(context_.fonts.semibold, text, 24.0f, r.w - 40.0f), r.x + 20.0f, baseline(r.cy(), 24.0f), 24.0f, k.danger);
		y += kBannerH + 8.0f;
	}
}

void SearchSection::draw_card(const SectionDraw &d, const sr::Hit &h, int index, const Rect &c) const {
	const Tokens &k = tokens();
	const float f = focus_amount(index);
	DepthScope scope(d.list, c, depth_, index);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	if (scope.dim() > 0.0f)
		d.list.rounded_rect(c, context_.theme.radius_card, Color{0.0f, 0.0f, 0.0f, scope.dim()});
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, f);

	const float tx = c.x + 24.0f, tw = c.w - 48.0f;
	const hui::ui::FontRef &font = context_.fonts.semibold;
	std::vector<std::string> lines = wrap_name(font, h.title, 26.0f, tw, 2);
	float ty = c.y + 30.0f;
	for (const std::string &line : lines) {
		hui::ui::text(d.list, font, line, tx, ty, 26.0f, scope.tint(k.text));
		ty += 30.0f;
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
	hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, joined(meta), 24.0f, tw), tx, c.y + 96.0f, 24.0f, scope.tint(k.muted));

	float x = tx;
	const float cy = c.y + c.h - 30.0f;
	const std::string fmt = format_badge(h);
	if (!fmt.empty())
		x += draw_chip(d.list, x, cy, fmt, scope.tint(k.accent)) + 8.0f;
	const std::string tid = title_id_badge(h);
	if (!tid.empty())
		x += draw_chip(d.list, x, cy, tid, scope.tint(k.muted)) + 8.0f;
	const float cache_w = font.measure(cache_label(h), 22.0f) + 26.0f;
	hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, origin_line(h), 22.0f, std::max(c.x + c.w - 24.0f - cache_w - 10.0f - x, 0.0f)),
	              x, baseline(cy, 22.0f), 22.0f, scope.tint(k.muted));
	draw_chip(d.list, c.x + c.w - 24.0f - cache_w, cy, cache_label(h), scope.tint(cache_color(h)));
}

void SearchSection::draw_grid(const SectionDraw &d, float top) const {
	const float bottom = kArea.y + kArea.h;
	const float scroll = scroll_.offset();
	const float x0 = kArea.x - 24.0f, w = kArea.w + 48.0f;
	const int focused = depth_.focused();
	const int cells = std::min(cells_, static_cast<int>(visible_.size()));
	const GridSpan on_screen = visible_span(cells, kGridMetrics, scroll, bottom - top, kCardH + kGapY);
	auto cell_rect = [&](int i) {
		return Rect{kArea.x + (kArea.w - 2.0f * kCardW - kGapX) / 2.0f + static_cast<float>(i % 2) * (kCardW + kGapX),
		            top + static_cast<float>(i / 2) * (kCardH + kGapY) - scroll, kCardW, kCardH};
	};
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
	const Tokens &k = tokens();
	// Inline under the filters, without a panel over the results area.
	const float cx = kArea.cx();
	const float icon_y = grid_top() + 46.0f;
	d.list.circle(cx, icon_y, 34.0f, k.accent.with_alpha(0.12f));
	d.list.ring(cx, icon_y, 34.0f, 2.0f, k.accent.with_alpha(0.45f));
	if (warning)
		draw_warning_icon(d.list, cx, icon_y, 34.0f, k.danger);
	else
		draw_section_icon(d.list, context_.fonts, SectionId::Search, cx, icon_y, 34.0f, k.accent);
	hui::ui::text(d.list, context_.fonts.display, headline, cx, icon_y + 74.0f, 34.0f, k.text, Align::center);
	if (!body.empty())
		hui::ui::paragraph(d.list, context_.fonts.regular, body, cx, icon_y + 116.0f, 26.0f, std::min(kArea.w - 120.0f, 900.0f), 36.0f, k.muted, 3, Align::center);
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
	const bool caret = std::fmod(d.time, 1.0f) < 0.6f && search_open_;
	paint.field(field, query_, caret, hui::ui::Look{search_open_ ? 1.0f : 0.0f, 0.0f, false});
	if (query_.empty())
		hui::ui::text(list, context_.fonts.regular, "Search games, releases, title IDs", field.x + 22.0f, baseline(field.cy(), 26.0f), 26.0f, k.muted);
	hui::ui::Canvas canvas{list, context_.fonts, d.glass_texture, d.time};
	keys_.draw(canvas);
	list.pop_transform();
	list.pop_opacity();
}

void SearchSection::draw(const SectionDraw &d) const {
	const Tokens &k = tokens();
	draw_header(d);
	draw_search_box(d);
	draw_provider_row(d);
	draw_quick_row(d);
	const float top = grid_top();
	draw_banners(d, kArea.y + kHeaderH + kSearchBoxH + 122.0f);
	if (cells_ > 0) {
		draw_grid(d, top);
	} else if (loading_) {
		const std::string full = searching_text();
		const std::string text = fitted(context_.fonts.semibold, full, 30.0f, kArea.w - 140.0f);
		const float cx = kArea.cx(), cy = grid_top() + 72.0f;
		const float w = context_.fonts.semibold.measure(text, 30.0f);
		for (int i = 0; i < 3; i++) {
			const float pulse = context_.reduced_motion ? 0.7f : 0.45f + 0.55f * hui::ui::breathe(d.time * 1.1f + static_cast<float>(i) * 0.16f, 1.0f);
			d.list.circle(cx - w / 2.0f - 22.0f + static_cast<float>(i) * 14.0f, cy - 2.0f, 4.0f, k.accent.with_alpha(0.8f * pulse));
		}
		hui::ui::text(d.list, context_.fonts.semibold, text, cx + 10.0f, baseline(cy, 30.0f), 30.0f, k.muted, Align::center);
	} else if (!error_.empty() && !have_reply_) {
		draw_state(d, "Search is unavailable", error_, true);
	} else if (have_reply_) {
		if (!query_.empty() || quick_.any())
			draw_state(d, "No matches for these filters", query_.empty() ? std::string("No results match the filters that are on.") : "No results match \"" + query_ + "\".", false);
		else
			draw_state(d, "No results", "Nothing was found on Knaben or BTDigg for this search.", false);
	} else {
		draw_state(d, "Search games", "Type a game name or choose a quick filter to search.", false);
	}
	if (search_amount_ > 0.005f)
		draw_search(d);
	viewer_.draw(d);
}

} // namespace

std::unique_ptr<Section> make_search_section(SectionContext &context) { return std::make_unique<SearchSection>(context); }

} // namespace dm::ui
