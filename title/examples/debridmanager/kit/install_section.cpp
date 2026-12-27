// Debrid Manager - the Install screen. See install_section.hpp for what it does; core/installs.hpp holds what it knows.
//
// Layout (the content area is 1368 x 790 at 456,142):
//   header      the status line ("2 ready to install, 1 installing") and the ShadowMountPlus version
//   banner      ShadowMountPlus missing or limited (only when it says something)
//   live        the Stream Install that is running: how far, how fast, the last 60 seconds, and Stop (core/downloads.hpp has the model)
//   queue       the install of a downloaded package that is running, with the amber filament, and Cancel (only while something installs)
//   grid        648 x 164 cards, two to a row, scrolled by a Scroller; the focused card lifts (focus depth)
//   details     over the whole screen: the game's art, dimmed, and a 640 px glass panel on the right
//   drives      a centred glass dialog listing the drives with their free space (game folders and images)
//   question    a centred glass dialog for a guard that wants a word
#include "install_section.hpp"

#include "../core/installs.hpp"
#include "depth.hpp"
#include "filament.hpp"
#include "icons.hpp"
#include "theme.hpp"
#include "light_draw.hpp"
#include "ui_util.hpp"
#include "ui/motion.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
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
using util::baseline;
using util::fitted;
using util::smooth01;

namespace {

constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};   // App::content_rect(); update() is not handed it
constexpr float kHeaderH = 64.0f;
constexpr float kCardW = 648.0f, kCardH = 164.0f, kGapX = 24.0f, kGapY = 20.0f;
constexpr float kFadeH = 44.0f;
constexpr float kStripH = 124.0f, kStripGap = 16.0f;
constexpr float kLiveH = 212.0f, kPlotW = 440.0f;   // the running Stream Install, and its graph
constexpr float kPanelW = 640.0f;
// Polish P3 and fix round 1 (S3): the Install details panel floats over the game's art and lets it show through. With the art in, the art
// behind is veiled by kArtVeil (what the whole screen sees); the panel's glass has a thin graphite surface (kClearGlassSurface, theme.hpp) and,
// on top of it, a frost that is dense at the panel's left edge, where the labels sit, and fades to nothing at its right edge. Measured in the
// PNG (install-details-glass): every line of text stays at 4.5:1 or better against the backing behind it, with the picture's sun behind the
// labels. Without art (a disk image, or the picture not there yet) the panel lies over the landscape and keeps today's look: the 0.46 veil and
// the same graphite as the other glass panels (kPlainVeil, kPlainCover over the clear glass). The two looks are mixed by how much art is shown.
constexpr float kArtVeil = 0.40f;
constexpr float kDetailsFrost = 0.80f;
constexpr float kPlainVeil = 0.46f;
constexpr float kPlainCover = 0.6365f;   // over kClearGlassSurface: the same graphite as the glass theme's 0.62 surface under a 0.12 cover
constexpr float kIcon = 132.0f;
constexpr float kScreenW = hui::gfx::kVirtualWidth, kScreenH = hui::gfx::kVirtualHeight;
constexpr int kDriveRows = 6;

const char *const kDot = "  \xC2\xB7  ";

// text lines at most `max_lines`, the last one cut with an ellipsis when there is more
std::vector<std::string> lines_of(const hui::ui::FontRef &font, const std::string &text, float size, float width, size_t max_lines) {
	std::vector<std::string> lines = font.font->wrap(text, size, width);
	if (lines.size() > max_lines) {
		std::string rest;
		for (size_t i = max_lines - 1; i < lines.size(); i++)
			rest += (rest.empty() ? "" : " ") + lines[i];
		lines.resize(max_lines);
		lines.back() = font.font->fit(rest + "...", size, width);
	}
	return lines;
}

Color tone_color(Tone tone) {
	const Tokens &k = tokens();
	switch (tone) {
	case Tone::Good: return k.success;
	case Tone::Bad: return k.danger;
	case Tone::Busy:
	case Tone::Warning: return k.accent;
	case Tone::Neutral: break;
	}
	return k.muted;
}

// "Internal storage", "USB drive 1", "Extended storage 1": what the service calls a drive, from a folder on it
std::string drive_name(const std::string &path) {
	const auto number = [&](const char *prefix) {
		const size_t at = path.find(prefix);
		if (at == std::string::npos)
			return -1;
		const size_t digit = at + std::string(prefix).size();
		return digit < path.size() && path[digit] >= '0' && path[digit] <= '9' ? path[digit] - '0' : -1;
	};
	if (path.compare(0, 8, "/mnt/usb") == 0 && number("/mnt/usb") >= 0)
		return "USB drive " + std::to_string(number("/mnt/usb") + 1);
	if (path.compare(0, 8, "/mnt/ext") == 0 && number("/mnt/ext") >= 0)
		return "Extended storage " + std::to_string(number("/mnt/ext") + 1);
	return "Internal storage";
}

const char *hint_label(inst::ActionKind kind) {
	switch (kind) {
	case inst::ActionKind::Install: return "Install";
	case inst::ActionKind::AddToLibrary: return "Add to library";
	case inst::ActionKind::InstallAgain: return "Install again";
	case inst::ActionKind::AddAgain: return "Add again";
	case inst::ActionKind::Retry: return "Retry";
	case inst::ActionKind::Cancel: return "Cancel install";
	case inst::ActionKind::None: break;
	}
	return "";
}

// What kind of thing an item is, drawn in the card's picture box when it has no picture: a package, a game folder, a disc
void draw_source_glyph(DrawList &l, inst::Source source, float cx, float cy, float size, Color c) {
	const float s = size / 64.0f;
	if (source == inst::Source::Folder) {
		l.rounded_rect({cx - 28.0f * s, cy - 22.0f * s, 28.0f * s, 12.0f * s}, 5.0f * s, c.with_alpha(0.85f));
		l.rounded_rect({cx - 31.0f * s, cy - 15.0f * s, 62.0f * s, 42.0f * s}, 8.0f * s, c);
	} else if (source == inst::Source::Image) {
		l.circle(cx, cy, 28.0f * s, c);
		l.circle(cx, cy, 10.0f * s, tokens().raised);
		l.ring(cx, cy, 20.0f * s, 2.0f * s, tokens().raised.with_alpha(0.6f));
	} else {
		l.bordered_rect({cx - 30.0f * s, cy - 26.0f * s, 60.0f * s, 52.0f * s}, 9.0f * s, c.with_alpha(0.18f), 3.5f * s, c);
		l.line(cx - 30.0f * s, cy - 8.0f * s, cx + 30.0f * s, cy - 8.0f * s, 3.5f * s, c);
		l.line(cx, cy - 26.0f * s, cx, cy - 8.0f * s, 3.5f * s, c);
	}
}

// The part of a picture that covers a target of `target_aspect` (width / height): a uv rectangle
Rect cover_uv(float picture_aspect, float target_aspect) {
	if (picture_aspect <= 0.0f)
		return hui::gfx::kFullUv;
	if (picture_aspect > target_aspect) {
		const float w = target_aspect / picture_aspect;
		return {(1.0f - w) / 2.0f, 0.0f, w, 1.0f};
	}
	const float h = picture_aspect / target_aspect;
	return {0.0f, (1.0f - h) / 2.0f, 1.0f, h};
}

Color stream_color(const dl::Item &it) {
	const Tokens &k = tokens();
	return it.tone == Tone::Good ? k.success : it.tone == Tone::Bad ? k.danger : it.look == dl::Look::Active ? k.accent : k.muted;
}

const char *stream_hint(dl::ActionKind kind) {
	return kind == dl::ActionKind::Stop ? "Stop" : kind == dl::ActionKind::Answer ? "Answer" : "Remove from list";
}

// A package that comes from the internet: the box of draw_source_glyph with an arrow into it
void draw_stream_glyph(DrawList &l, float cx, float cy, float size, Color c) {
	const float s = size / 64.0f;
	l.bordered_rect({cx - 30.0f * s, cy - 26.0f * s, 60.0f * s, 52.0f * s}, 9.0f * s, c.with_alpha(0.18f), 3.5f * s, c);
	l.line(cx, cy - 15.0f * s, cx, cy + 13.0f * s, 4.0f * s, c);
	l.line(cx - 11.0f * s, cy + 3.0f * s, cx, cy + 14.0f * s, 4.0f * s, c);
	l.line(cx + 11.0f * s, cy + 3.0f * s, cx, cy + 14.0f * s, 4.0f * s, c);
}

// One card of the grid: a Stream Install, or something in a finished download (they point into the section's lists)
struct Cell {
	const dl::Item *stream = nullptr;
	const inst::Item *item = nullptr;
	const std::string &key() const { return stream ? stream->key : item->path; }
};

struct CardFx {
	float shown = 0.0f;   // the fraction as drawn
	float phase = 0.0f;   // pixels the shimmer has travelled
};

} // namespace

class InstallSection final : public Section {
public:
	explicit InstallSection(SectionContext &context) : context_(context), flow_(context.results, context.toasts) {
		pick_pill_.snap({});
	}

	SectionId id() const override { return SectionId::Install; }

	void enter() override {
		close_layers();
		cell_ = 0;
		focus_key_.clear();
		zone_ = Zone::Grid;
		scroll_.position.snap(0.0f);
		rebuild();
		fetch_destinations();
	}
	void leave() override { close_layers(); }

	bool focusable() const override { return connected_ && (!cells_.empty() || live_); }
	bool dialog_open() const override {
		return details_open_ || pick_open_ || flow_.prompt().open || details_amount_ > 0.02f || pick_amount_ > 0.02f || prompt_amount_ > 0.02f;
	}
	bool wants_rail() const override { return want_rail_; }
	std::span<const Hint> hints(bool) const override { return hints_; }
	Rect focus_rect() const override { return focus_rect_; }
	int depth() const override { return 0; }

	bool back() override {
		if (flow_.prompt().open) {
			flow_.close();
			return true;
		}
		if (pick_open_) {
			pick_open_ = false;
			return true;
		}
		if (details_open_) {
			details_open_ = false;
			return true;
		}
		return dialog_open();
	}

	void open_install(int job_id) override {
		pending_job_ = job_id;
		pending_age_ = 0.0f;
	}

	// Triangle from the rail: Look again, as in the list (Square is the focused item's action, so it stays there). The list may be empty:
	// then the rail is the only place to press it.
	RailFacts rail_facts() const override {
		RailFacts facts;
		facts.look_again = connected_ && !dialog_open();
		return facts;
	}
	RailResult run_rail_action(RailAction action, hui::ui::Feedback &fb) override {
		if (action != RailAction::LookAgain || !rail_facts().look_again)
			return RailResult::None;
		look_again(fb);
		return RailResult::Done;
	}

	// The OPTIONS menu: what can be done to the focused item without opening its details, and the list-wide clean-up. The three are
	// always there while the list has items (so the menu keeps its shape while the list changes under it); each says why when it
	// cannot be done now. Only "Delete downloaded files" deletes anything, and it asks first; the game is never uninstalled.
	std::vector<std::string> menu_actions() const override {
		if (!connected_ || (cells_.empty() && !live_))
			return {};
		return {"Remove from list", "Delete downloaded files", "Clear installed from list"};
	}
	void run_menu_action(int index, hui::ui::Feedback &fb) override {
		bool asked = false;
		if (index == 2) {
			asked = flow_.ask_clear_installed(inst::clearable_installed(rows_), static_cast<int>(std::count_if(streams_.begin(), streams_.end(), [](const dl::Item &it) {
				return it.raw == "installed";
			})));
		} else if (const dl::Item *stream = focused_stream()) {
			if (index == 1)
				context_.toasts.push("It is installed while it downloads: there is no downloaded file to delete.", ToastKind::Info, 5.0f);
			else if (stream->busy)
				context_.toasts.push("This is being installed. Stop it first.", ToastKind::Info, 5.0f);
			else {
				dl::Action remove;
				remove.kind = dl::ActionKind::Remove;
				flow_.run_stream(*stream, remove);
				fb.play(Cue::select);
				return;
			}
		} else if (const inst::Item *it = focused_item()) {
			asked = index == 0 ? flow_.ask_dismiss(*it) : flow_.ask_delete_files(*it);
		} else {
			context_.toasts.push("Choose an item first.", ToastKind::Info, 4.0f);
		}
		if (asked)
			context_.navigation.want_focus = true;   // the question has the pad, even if the rail had it
		fb.play(asked ? Cue::modal_open : Cue::error);
	}

	void update(const SectionFrame &f) override;
	void draw(const SectionDraw &d) const override;

private:
	// ---- geometry ----
	float grid_top() const { return kArea.y + kHeaderH + banner_h_ + live_h_ + strip_h_; }
	Rect live_rect() const { return {kArea.x, kArea.y + kHeaderH + banner_h_, kArea.w, kLiveH}; }
	Rect strip_rect() const { return {kArea.x, kArea.y + kHeaderH + banner_h_ + live_h_, kArea.w, kStripH}; }
	Rect banner_rect() const { return {kArea.x, kArea.y + kHeaderH, kArea.w, banner_h_ - 14.0f}; }
	Rect cell_rect(int i) const {
		const int col = i % 2, row = i / 2;
		return {kArea.x + (kArea.w - 2.0f * kCardW - kGapX) / 2.0f + static_cast<float>(col) * (kCardW + kGapX),
		        grid_top() + static_cast<float>(row) * (kCardH + kGapY) - scroll_.offset(), kCardW, kCardH};
	}
	static Rect panel_rect() { return {kArea.x + kArea.w - kPanelW, 118.0f, kPanelW, 832.0f}; }
	static Rect pick_panel(int rows) { return {(kScreenW - 840.0f) / 2.0f, 150.0f, 840.0f, 250.0f + 76.0f * static_cast<float>(std::max(rows, 1))}; }
	static Rect pick_row(int visible_index, int rows) {
		const Rect r = pick_panel(rows);
		return {r.x + 24.0f, r.y + 194.0f + static_cast<float>(visible_index) * 76.0f, r.w - 48.0f, 72.0f};
	}
	static Rect action_button() { return {panel_rect().x + 32.0f, panel_rect().y + panel_rect().h - 32.0f - 72.0f, kPanelW - 64.0f, 72.0f}; }

	// ---- state ----
	void rebuild();
	void close_layers() {
		details_open_ = pick_open_ = false;
		details_amount_ = pick_amount_ = prompt_amount_ = 0.0f;
		flow_.close();
	}
	const inst::Item *find(const std::string &path) const {
		for (const inst::Item &it : rows_)
			if (it.path == path)
				return &it;
		return nullptr;
	}
	const dl::Item *find_stream(const std::string &key) const {
		for (const dl::Item &it : streams_)
			if (it.key == key)
				return &it;
		return nullptr;
	}
	Cell focused_cell() const { return zone_ == Zone::Grid && cell_ >= 0 && static_cast<size_t>(cell_) < cells_.size() ? cells_[static_cast<size_t>(cell_)] : Cell(); }
	const inst::Item *focused_item() const { return focused_cell().item; }
	const dl::Item *focused_stream() const { return zone_ == Zone::Live ? live_ : focused_cell().stream; }
	int busy_count() const { return counts_.busy; }
	bool strip_shown() const { return counts_.busy > 0; }

	void run_action(const inst::Item &item, hui::ui::Feedback &fb);
	void run_stream(const dl::Item &item, hui::ui::Feedback &fb);
	void open_details(const std::string &key) {
		details_open_ = true;
		details_key_ = key;
		art_shown_ = 0.0f;
		art_time_ = 0.0f;
	}
	void open_picker(const inst::Item &item);
	void fetch_destinations();
	std::string last_drive() const;
	void build_hints();

	void input_grid(const SectionFrame &f);
	void look_again(hui::ui::Feedback &fb);
	void input_details(const SectionFrame &f);
	void input_picker(const SectionFrame &f);
	void input_prompt(const SectionFrame &f);

	// ---- drawing ----
	float draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const;
	Rect draw_picture(DrawList &list, const inst::Item &item, const Rect &box, float radius, float dim, float alpha) const;
	void draw_header(const SectionDraw &d) const;
	void draw_banner(const SectionDraw &d) const;
	void draw_live(const SectionDraw &d) const;
	void draw_strip(const SectionDraw &d) const;
	void draw_card(const SectionDraw &d, size_t index, const Rect &c) const;
	void draw_grid(const SectionDraw &d) const;
	void draw_empty(const SectionDraw &d) const;
	float draw_details_panel(const SectionDraw &d, const inst::Item *item) const;
	void draw_details(const SectionDraw &d) const;
	void draw_stream_details(const SectionDraw &d) const;
	void draw_picker(const SectionDraw &d) const;
	void draw_prompt(const SectionDraw &d) const;

	SectionContext &context_;
	inst::InstallFlow flow_;
	bool connected_ = false;
	bool want_rail_ = false;
	float time_ = 0.0f;
	uint64_t revision_ = ~0ull, streams_revision_ = ~0ull;

	// the data, rebuilt when an answer arrives
	std::vector<inst::Item> rows_;
	std::vector<dl::Item> streams_;   // the Stream Installs
	const dl::Item *live_ = nullptr;  // the one that is running: above the grid, not in it
	std::vector<Cell> cells_;         // the grid: the other Stream Installs, what is in the downloads, then the installed Stream Installs
	inst::Counts counts_;             // of rows_
	inst::Banner banner_;
	float banner_h_ = 0.0f, live_h_ = 0.0f, strip_h_ = 0.0f;
	bool kraken_copy_ = false;
	std::string strip_title_;     // "Installing Lantern Keeper"
	std::string strip_more_;      // "2 more waiting: ..."
	double strip_fraction_ = -1.0;

	// focus
	int cell_ = 0;
	std::string focus_key_, last_focus_;
	enum class Zone { Live, Strip, Grid };
	Zone zone_ = Zone::Grid;
	std::string live_key_;
	FocusDepth depth_, live_depth_{1}, strip_depth_{1};
	hui::ui::Scroller scroll_;
	float focus_age_ = 0.0f;
	Rect focus_rect_;
	std::vector<Hint> hints_;
	std::map<std::string, CardFx> fx_;
	CardFx live_fx_, strip_fx_;
	double ceiling_ = 1048576.0;      // the top of the graph
	float since_poll_ = 0.0f;         // seconds since the newest answer: the graph slides by it

	// the details panel
	bool details_open_ = false;
	Presence details_amount_;
	std::string details_key_;
	float art_shown_ = 0.0f;
	float art_time_ = 0.0f;        // debrid-manager: Polish P2. Seconds since the details opened: the art's zoom and drift
	int pending_job_ = 0;          // a finished download's Install button: open on its items once they are listed
	float pending_age_ = 0.0f;

	// the drive picker
	bool pick_open_ = false;
	Presence pick_amount_;
	std::string pick_key_;
	inst::Destinations dest_;
	bool dest_loading_ = false;
	std::string dest_error_;
	int pick_focus_ = 0, pick_top_ = 0;
	uint64_t pick_epoch_ = 0;
	hui::ui::SpringRect pick_pill_;

	// the question
	Presence prompt_amount_;
};

// ---------- data ----------

void InstallSection::rebuild() {
	const inst::Installs &in = context_.installs.value();
	rows_ = inst::ordered(in.items);
	counts_ = inst::counts_of(in.items);
	revision_ = context_.installs.revision();
	streams_ = dl::installs_of(context_.downloads.items());
	if (streams_revision_ != context_.downloads.revision())
		since_poll_ = 0.0f;
	streams_revision_ = context_.downloads.revision();
	live_ = !streams_.empty() && streams_[0].active ? &streams_[0] : nullptr;
	cells_.clear();
	for (const dl::Item &it : streams_)
		if (&it != live_ && it.raw != "installed")
			cells_.push_back({&it, nullptr});
	for (const inst::Item &it : rows_)
		cells_.push_back({nullptr, &it});
	for (const dl::Item &it : streams_)
		if (it.raw == "installed")
			cells_.push_back({&it, nullptr});
	const bool settled = context_.installs.answers() >= 2 || in.smp.available;
	banner_ = inst::banner_of(in.smp, settled);

	// the queue's words
	kraken_copy_ = false;
	strip_title_.clear();
	strip_more_.clear();
	strip_fraction_ = -1.0;
	const inst::Item *running = nullptr;
	int waiting = 0;
	std::vector<std::string> waiting_titles;
	const auto named = [](const inst::Item &it) {
		const std::string t = inst::title_of(it);
		return it.kind == inst::Kind::Patch || it.kind == inst::Kind::Dlc ? t + " (" + inst::kind_label(it) + ")" : t;
	};
	for (const inst::Item &it : rows_) {
		if (it.busy() && it.via == "kraken")
			kraken_copy_ = true;
		if (it.state == inst::State::Installing && !running)
			running = &it;
		else if (it.state == inst::State::Queued || it.state == inst::State::Starting) {
			waiting++;
			waiting_titles.push_back(named(it));
		}
	}
	if (running) {
		strip_title_ = "Installing " + inst::title_of(*running);
		strip_fraction_ = inst::fraction_of(in, *running);
		if (running->via == "kraken") {
			strip_more_ = running->note.empty() ? "Manage the copy in Kraken Mount under Files." : running->note;
			if (!running->note.empty()) {
				strip_title_ = "Registering " + inst::title_of(*running);
				strip_fraction_ = -1.0;
			}
		}
	} else if (waiting > 0) {
		strip_title_ = "Starting the install";
	}
	if (waiting > 0 && strip_more_.empty()) {
		strip_more_ = "Waiting: " + waiting_titles[0];
		if (waiting > 1)
			strip_more_ += waiting == 2 ? ", " + waiting_titles[1] : ", " + waiting_titles[1] + " and " + std::to_string(waiting - 2) + " more";
	}
}

// ---------- actions ----------

// The drives and the one the service has saved as the last choice: asked when the section opens, again when the picker opens and
// after an install is accepted, so the details panel and the picker always name the same drive
void InstallSection::fetch_destinations() {
	const uint64_t epoch = ++pick_epoch_;
	context_.results.submit(api::installs_destinations(), [this, epoch](const ActionResult &r) {
		if (epoch != pick_epoch_)
			return;
		dest_loading_ = false;
		if (!r.reply.ok) {
			dest_error_ = r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error.empty() ? "The drives could not be listed." : r.reply.error;
			return;
		}
		dest_error_.clear();
		dest_ = inst::parse_destinations(r.reply.json);
		if (dest_.drives.empty())
			dest_error_ = "No drive is available to install to.";
		if (pick_open_) {
			pick_focus_ = inst::selected_index(dest_);
			pick_top_ = std::clamp(pick_focus_ - kDriveRows + 1, 0, std::max(0, static_cast<int>(dest_.drives.size()) - kDriveRows));
			pick_pill_.snap(pick_row(pick_focus_ - pick_top_, static_cast<int>(dest_.drives.size())));
		}
	});
}

// The drive the last folder or image went to: the service's saved choice, else what GET installs says
std::string InstallSection::last_drive() const {
	if (dest_.known && !dest_.selected.empty())
		return dest_.selected;
	return context_.installs.value().settings.install_destination;
}

void InstallSection::open_picker(const inst::Item &item) {
	pick_open_ = true;
	pick_key_ = item.path;
	pick_focus_ = 0;
	pick_top_ = 0;
	dest_error_.clear();
	dest_loading_ = !dest_.known;
	if (dest_.known) {
		pick_focus_ = inst::selected_index(dest_);
		pick_top_ = std::clamp(pick_focus_ - kDriveRows + 1, 0, std::max(0, static_cast<int>(dest_.drives.size()) - kDriveRows));
		pick_pill_.snap(pick_row(pick_focus_ - pick_top_, static_cast<int>(dest_.drives.size())));
	}
	fetch_destinations();
}

void InstallSection::run_action(const inst::Item &item, hui::ui::Feedback &fb) {
	const inst::Action action = inst::action_for(item);
	if (action.kind == inst::ActionKind::None || !action.enabled) {
		if (!action.reason.empty())
			context_.toasts.push(action.reason, ToastKind::Info, 5.0f);
		fb.play(Cue::error);
		return;
	}
	if (action.kind == inst::ActionKind::Cancel) {
		flow_.cancel(item);
		fb.play(Cue::select);
		return;
	}
	if (action.needs_destination()) {
		open_picker(item);
		fb.play(Cue::modal_open);
		return;
	}
	flow_.add(item, std::string());
	fb.play(Cue::select);
}

// Stop, Answer or Remove from list
void InstallSection::run_stream(const dl::Item &item, hui::ui::Feedback &fb) {
	const std::vector<dl::Action> actions = dl::actions_for(item, false);
	if (const dl::Action *primary = dl::primary_action(actions))
		fb.play(flow_.run_stream(item, *primary) ? Cue::modal_open : Cue::select);
}

// ---------- update ----------

void InstallSection::update(const SectionFrame &f) {
	const float dt = f.dt;
	const bool reduced = context_.reduced_motion;
	time_ += dt;
	connected_ = f.snapshot.connected();
	want_rail_ = false;

	since_poll_ += dt;
	if (context_.installs.revision() != revision_ || context_.downloads.revision() != streams_revision_)
		rebuild();

	// layout that follows the data: the banner's height and the queue strip's
	{
		float h = 0.0f;
		if (banner_.show) {
			const std::vector<std::string> body = context_.fonts.regular.font->wrap(banner_.body, 24.0f, kArea.w - 40.0f - 84.0f);
			h = 22.0f + 34.0f + 32.0f * static_cast<float>(std::min<size_t>(body.size(), 2)) + 18.0f + 14.0f;
		}
		banner_h_ = h;
		live_h_ = live_ ? kLiveH + kStripGap : 0.0f;
		strip_h_ = strip_shown() ? kStripH + kStripGap : 0.0f;
	}
	if (live_) {
		live_key_ = live_->key;
	} else if (zone_ == Zone::Live) {
		zone_ = Zone::Grid;   // it ended: its card in the grid says how
		focus_key_ = live_key_;
	}

	// the focused card keeps its place when the list changes under it
	const int n = static_cast<int>(cells_.size());
	if (n > 0) {
		if (!focus_key_.empty())
			for (int i = 0; i < n; i++)
				if (cells_[static_cast<size_t>(i)].key() == focus_key_) {
					cell_ = i;
					break;
				}
		cell_ = std::clamp(cell_, 0, n - 1);
		focus_key_ = cells_[static_cast<size_t>(cell_)].key();
	} else {
		cell_ = 0;
		focus_key_.clear();
	}
	if (!strip_shown() && zone_ == Zone::Strip)
		zone_ = Zone::Grid;
	if (n == 0 && live_)
		zone_ = Zone::Live;

	// "Install" on a finished download: open on its first item once the service lists it (it may need a moment)
	if (pending_job_ != 0) {
		pending_age_ += dt;
		bool done = false;
		for (int i = 0; i < n && !done; i++)
			if (const inst::Item *it = cells_[static_cast<size_t>(i)].item; it && it->job_id == pending_job_) {
				cell_ = i;
				focus_key_ = it->path;
				zone_ = Zone::Grid;
				open_details(it->path);
				done = true;
			}
		if (done || pending_age_ > 6.0f)
			pending_job_ = 0;
	}

	// what the flow decided: an install went in (the panels close and the list follows), or a question is up
	for (int64_t key : flow_.take_deletes())
		context_.navigation.delete_accepted(key);   // the shell follows the deletion and toasts how it went
	flow_.tick(f.dt);
	if (flow_.take_accepted()) {
		pick_open_ = false;
		details_open_ = false;
		context_.source.refresh();
		fetch_destinations();   // a folder or image just went to a drive: that is the last one now
	}
	if (details_open_ && !find(details_key_) && !find_stream(details_key_))
		details_open_ = false;
	if (pick_open_ && !find(pick_key_))
		pick_open_ = false;

	if (f.focused) {
		if (flow_.prompt().open)
			input_prompt(f);
		else if (pick_open_)
			input_picker(f);
		else if (details_open_)
			input_details(f);
		else
			input_grid(f);
	}
	if (n == 0)
		cell_ = 0;
	else {
		cell_ = std::clamp(cell_, 0, n - 1);
		focus_key_ = cells_[static_cast<size_t>(cell_)].key();
	}

	// ---- motion ----
	// debrid-manager: Polish P2. Panels open on the theme's spring and close faster (Reduce motion: a plain fade), core/motion.hpp
	const auto approach = [&](Presence &value, bool open) { value.step(open, dt, reduced); };
	approach(details_amount_, details_open_);
	approach(pick_amount_, pick_open_);
	approach(prompt_amount_, flow_.prompt().open);
	if (pick_open_) {
		const int rows = static_cast<int>(dest_.drives.size());
		pick_pill_.target(pick_row(std::clamp(pick_focus_ - pick_top_, 0, kDriveRows - 1), rows));
	}
	pick_pill_.update(dt);
	if (reduced && pick_open_)
		pick_pill_.snap(pick_row(std::clamp(pick_focus_ - pick_top_, 0, kDriveRows - 1), static_cast<int>(dest_.drives.size())));

	// the art fades in when it arrives
	if (details_open_) {
		art_time_ += dt;
		const inst::Item *it = find(details_key_);
		const bool has_art = it && it->source == inst::Source::Folder && context_.images.art(it->path).texture != 0;
		art_shown_ = reduced ? (has_art ? 1.0f : 0.0f) : ease_toward(art_shown_, has_art ? 1.0f : 0.0f, dt, 0.25f);
	}

	if (depth_.count() != n)
		depth_.resize(n);
	depth_.focus(f.focused && zone_ == Zone::Grid && !dialog_open() ? cell_ : -1);
	depth_.update(dt, reduced);
	live_depth_.focus(f.focused && zone_ == Zone::Live && !dialog_open() ? 0 : -1);
	live_depth_.update(dt, reduced);
	strip_depth_.focus(f.focused && zone_ == Zone::Strip && !dialog_open() ? 0 : -1);
	strip_depth_.update(dt, reduced);

	const float view = kArea.y + kArea.h - grid_top();
	const int rows = (n + 1) / 2;
	const float content = rows > 0 ? static_cast<float>(rows) * (kCardH + kGapY) - kGapY + 12.0f : 0.0f;
	if (n > 0) {
		const float start = static_cast<float>(cell_ / 2) * (kCardH + kGapY);
		scroll_.reveal(start, start + kCardH, view, kFadeH + 8.0f, content);
	} else {
		scroll_.position.target = 0.0f;
	}
	scroll_.update(dt);
	if (reduced)
		scroll_.position.snap(scroll_.position.target);

	if (focus_key_ != last_focus_) {
		last_focus_ = focus_key_;
		focus_age_ = 0.0f;
	}
	focus_age_ += dt;

	// each card's filament: the fraction eases toward the service's number, the shimmer travels
	std::set<std::string> live;
	const inst::Installs &in = context_.installs.value();
	for (const inst::Item &it : rows_) {
		if (it.state != inst::State::Installing && it.state != inst::State::Queued && it.state != inst::State::Starting)
			continue;
		live.insert(it.path);
		auto found = fx_.find(it.path);
		const bool fresh = found == fx_.end();
		CardFx &fx = fx_[it.path];
		const double fr = inst::fraction_of(in, it);
		const float target = fr < 0.0 ? 0.0f : static_cast<float>(fr);
		if (fresh || reduced || target < fx.shown - 0.02f)
			fx.shown = target;
		else
			fx.shown = ease_toward(fx.shown, target, dt, 0.30f);
		if (!reduced && it.state == inst::State::Installing)
			fx.phase = std::fmod(fx.phase + dl::shimmer_speed(25 * 1024 * 1024) * dt, 240.0f * 1000.0f);
	}
	if (live_) {
		const float target = static_cast<float>(live_->fraction());
		live_fx_.shown = reduced || target < live_fx_.shown - 0.02f ? target : ease_toward(live_fx_.shown, target, dt, 0.30f);
		if (!reduced)
			live_fx_.phase = std::fmod(live_fx_.phase + dl::shimmer_speed(live_->speed) * dt, 240.0f * 1000.0f);
		const double top = dl::chart_ceiling(context_.downloads.history().peak(live_->key) * 1.08);
		ceiling_ = reduced ? top : ceiling_ + (top - ceiling_) * (1.0 - std::exp(-static_cast<double>(dt) / 0.4));
	} else {
		live_fx_ = CardFx();
	}
	for (auto it = fx_.begin(); it != fx_.end();) {
		if (live.count(it->first))
			++it;
		else
			it = fx_.erase(it);
	}
	{
		const float target = strip_fraction_ < 0.0 ? 0.0f : static_cast<float>(strip_fraction_);
		strip_fx_.shown = reduced ? target : ease_toward(strip_fx_.shown, target, dt, 0.30f);
		if (!reduced)
			strip_fx_.phase = std::fmod(strip_fx_.phase + dl::shimmer_speed(25 * 1024 * 1024) * dt, 240.0f * 1000.0f);
	}

	// where the amber light goes
	focus_rect_ = {};
	if (f.focused) {
		if (zone_ == Zone::Live) {
			focus_rect_ = live_rect();
		} else if (zone_ == Zone::Strip) {
			focus_rect_ = strip_rect();
		} else if (n > 0) {
			const Rect c = cell_rect(cell_);
			const float y0 = std::max(c.y, kArea.y), y1 = std::min(c.y + c.h, kArea.y + kArea.h);
			focus_rect_ = {c.x, y0, c.w, std::max(y1 - y0, 0.0f)};
		}
	}
	build_hints();
}

void InstallSection::build_hints() {
	hints_.clear();
	if (flow_.prompt().open) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (pick_open_) {
		hints_.push_back({Button::dpad, "Choose a drive"});
		if (!dest_.drives.empty() && !dest_loading_)
			hints_.push_back({Button::cross, "Add here"});
		return;
	}
	if (details_open_) {
		if (const inst::Item *it = find(details_key_)) {
			const inst::Action a = inst::action_for(*it);
			if (a.kind != inst::ActionKind::None && a.enabled)
				hints_.push_back({Button::cross, hint_label(a.kind)});
			for (const inst::Tidy &t : inst::tidy_for(*it))
				if (t.enabled)
					hints_.push_back(t.kind == inst::TidyKind::RemoveFromList ? Hint{Button::triangle, "Remove from list"} : Hint{Button::square, "Delete downloaded files"});
		} else if (const dl::Item *stream = find_stream(details_key_)) {
			for (const dl::Action &a : dl::actions_for(*stream, false))
				hints_.push_back({a.primary ? Button::cross : Button::triangle, stream_hint(a.kind)});
		}
		return;
	}
	if (zone_ == Zone::Live) {
		hints_.push_back({Button::cross, "Stop"});
		hints_.push_back({Button::triangle, "Look again"});
		return;
	}
	if (zone_ == Zone::Strip) {
		if (!kraken_copy_)
			hints_.push_back({Button::cross, counts_.busy > 1 ? "Cancel all" : "Cancel install"});
		return;
	}
	if (const inst::Item *it = focused_item()) {
		hints_.push_back({Button::cross, "Details"});
		const inst::Action a = inst::action_for(*it);
		if (a.kind != inst::ActionKind::None && a.enabled)
			hints_.push_back({Button::square, hint_label(a.kind)});
	} else if (const dl::Item *stream = focused_stream()) {
		hints_.push_back({Button::cross, "Details"});
		const std::vector<dl::Action> actions = dl::actions_for(*stream, false);
		if (const dl::Action *primary = dl::primary_action(actions))
			hints_.push_back({Button::square, stream_hint(primary->kind)});
	}
	hints_.push_back({Button::triangle, "Look again"});
}

// ---------- the pad ----------

void InstallSection::input_grid(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	const int n = static_cast<int>(cells_.size());
	const auto go = [&](Zone zone) {
		zone_ = zone;
		f.feedback.play(Cue::focus);
	};

	if (zone_ == Zone::Live) {
		if (pad.nav == Direction::left)
			want_rail_ = true;
		else if (pad.nav == Direction::down && (strip_shown() || n > 0))
			go(strip_shown() ? Zone::Strip : Zone::Grid);
		else if (pad.is_pressed(Action::confirm) && live_)
			run_stream(*live_, f.feedback);
	} else if (zone_ == Zone::Strip) {
		if (pad.nav == Direction::left)
			want_rail_ = true;
		else if (pad.nav == Direction::down && n > 0)
			go(Zone::Grid);
		else if (pad.nav == Direction::up && live_)
			go(Zone::Live);
		if (pad.is_pressed(Action::confirm) && !kraken_copy_) {
			if (counts_.busy > 1) {
				flow_.ask_cancel_all(counts_.busy);   // several installs end with one press: ask first (as Downloads does)
				f.feedback.play(Cue::modal_open);
			} else {
				flow_.cancel_all();
				f.feedback.play(Cue::select);
			}
		}
	} else if (n > 0) {
		int next = cell_;
		switch (pad.nav) {
		case Direction::left:
			if (cell_ % 2 == 0)
				want_rail_ = true;
			else
				next = cell_ - 1;
			break;
		case Direction::right:
			if (cell_ % 2 == 0 && cell_ + 1 < n)
				next = cell_ + 1;
			break;
		case Direction::down:
			if (cell_ + 2 < n)
				next = cell_ + 2;
			else if (cell_ / 2 < (n - 1) / 2)
				next = n - 1;
			break;
		case Direction::up:
			if (cell_ >= 2)
				next = cell_ - 2;
			else if (strip_shown() || live_)
				go(strip_shown() ? Zone::Strip : Zone::Live);
			break;
		default: break;
		}
		if (next != cell_) {
			cell_ = next;
			f.feedback.play(Cue::focus);
		}
		const Cell cell = focused_cell();
		if ((cell.item || cell.stream) && pad.is_pressed(Action::confirm)) {
			open_details(cell.key());
			f.feedback.play(Cue::modal_open);
		} else if (cell.item && pad.is_pressed(Action::west)) {
			run_action(*cell.item, f.feedback);
		} else if (cell.stream && pad.is_pressed(Action::west)) {
			run_stream(*cell.stream, f.feedback);
		}
	}
	if (pad.is_pressed(Action::north))
		look_again(f.feedback);
}

// △ in the list and from the rail: ask the service to scan again
void InstallSection::look_again(hui::ui::Feedback &fb) {
	flow_.rescan();
	context_.source.refresh();
	context_.toasts.push("Looking for things to install...", ToastKind::Info, 2.5f);
	fb.play(Cue::tab);
}

void InstallSection::input_details(const SectionFrame &f) {
	using hui::Action;
	if (const dl::Item *stream = find_stream(details_key_)) {
		for (const dl::Action &a : dl::actions_for(*stream, false))
			if (f.pad.is_pressed(a.primary ? Action::confirm : Action::north))
				f.feedback.play(flow_.run_stream(*stream, a) ? Cue::modal_open : Cue::select);
		return;
	}
	const inst::Item *it = find(details_key_);
	if (!it)
		return;
	if (f.pad.is_pressed(Action::confirm)) {
		run_action(*it, f.feedback);
	} else if (f.pad.is_pressed(Action::north) && !it->busy()) {
		// Off the list, files untouched: the question says so, and starts on "Keep it"
		flow_.ask_dismiss(*it);
		f.feedback.play(Cue::modal_open);
	} else if (f.pad.is_pressed(Action::west)) {
		// The downloaded files go (the game does not): the question names the size and starts on "Keep"; an item that is being
		// installed, or whose files are gone, says why in a toast instead
		f.feedback.play(flow_.ask_delete_files(*it) ? Cue::modal_open : Cue::error);
	}
}

void InstallSection::input_picker(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	const int n = static_cast<int>(dest_.drives.size());
	if (n == 0 || dest_loading_)
		return;
	if (pad.nav == Direction::down && pick_focus_ + 1 < n) {
		pick_focus_++;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::up && pick_focus_ > 0) {
		pick_focus_--;
		f.feedback.play(Cue::focus);
	}
	if (pick_focus_ < pick_top_)
		pick_top_ = pick_focus_;
	if (pick_focus_ >= pick_top_ + kDriveRows)
		pick_top_ = pick_focus_ - kDriveRows + 1;
	if (pad.is_pressed(Action::confirm)) {
		if (const inst::Item *it = find(pick_key_)) {
			flow_.add(*it, dest_.drives[static_cast<size_t>(pick_focus_)].path);
			f.feedback.play(Cue::select);
		}
		pick_open_ = false;
	}
}

void InstallSection::input_prompt(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	// The focus is the flow's: a question that opens, or another that takes its place, starts on the safe choice (an older version, a
	// second copy, Cancel all, taking it off the list, deleting files)
	if (pad.nav == Direction::left && flow_.focus() > 0) {
		flow_.focus_to(0);
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::right && flow_.focus() < 1) {
		flow_.focus_to(1);
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm))
		f.feedback.play(flow_.press() ? Cue::select : Cue::back);
}

// ---------- drawing ----------

float InstallSection::draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const {
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float w = font.measure(text, 24.0f) + 30.0f;
	chip_fill(list, {x, cy - 18.0f, w, 36.0f}, 18.0f, fg);
	hui::ui::text(list, font, text, x + w / 2.0f, baseline(cy, 24.0f), 24.0f, fg, Align::center);
	return w;
}

// The item's icon0 in `box`, or its glyph while there is none
Rect InstallSection::draw_picture(DrawList &list, const inst::Item &item, const Rect &box, float radius, float dim, float alpha) const {
	const Tokens &k = tokens();
	list.rounded_rect(box, radius, mix(k.raised, k.page, dim).with_alpha(alpha));
	Picture p;
	if (item.has_icon)
		p = context_.images.icon(item.path, item.icon_revision);
	if (p.texture != 0) {
		list.image(p.texture, box, hui::gfx::kFullUv, dimmed(Color{1.0f, 1.0f, 1.0f, alpha}, dim), radius);
	} else {
		draw_source_glyph(list, item.source, box.cx(), box.cy(), box.w * 0.46f, dimmed(k.muted, dim).with_alpha(alpha));
	}
	return box;
}

void InstallSection::draw_header(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const inst::Installs &in = context_.installs.value();
	const inst::Counts counts = inst::with_streams(counts_, streams_);
	std::string status;
	Color color = k.muted;
	if (!connected_)
		status = "The service is not connected";
	else if (!in.known && streams_.empty())
		status = d.snapshot.installs.error.empty() ? "Looking for things to install..." : "Could not load what can be installed";
	else {
		status = inst::status_line(counts);
		if (counts.failed > 0 && counts.ready + counts.running + counts.waiting + counts.answers == 0)
			color = k.danger;
	}
	hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, status, 28.0f, kArea.w - 360.0f), kArea.x, kArea.y + 36.0f, 28.0f, color);
	if (in.smp.available) {
		const std::string name = in.smp.kraken ? "Kraken Mount" : "ShadowMountPlus";
		const std::string label = in.smp.version.empty() ? name : name + " " + in.smp.version;
		const float w = context_.fonts.regular.measure(label, 24.0f) + 30.0f;
		d.list.rounded_rect({kArea.x + kArea.w - w, kArea.y + 12.0f, w, 36.0f}, 18.0f, k.raised.with_alpha(0.8f));
		hui::ui::text(d.list, context_.fonts.regular, label, kArea.x + kArea.w - w / 2.0f, kArea.y + 12.0f + 18.0f + 24.0f * 0.36f, 24.0f, k.muted, Align::center);
	}
}

void InstallSection::draw_banner(const SectionDraw &d) const {
	if (!banner_.show)
		return;
	const Tokens &k = tokens();
	const Rect r = banner_rect();
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(r);
	const Color tone = banner_.problem ? k.accent : k.muted;
	draw_warning_icon(d.list, r.x + 44.0f, r.y + 54.0f, 40.0f, tone);
	hui::ui::text(d.list, context_.fonts.semibold, fitted(context_.fonts.semibold, banner_.title, 28.0f, r.w - 104.0f), r.x + 84.0f, r.y + 22.0f + 28.0f, 28.0f, k.text);
	const std::vector<std::string> body = lines_of(context_.fonts.regular, banner_.body, 24.0f, r.w - 104.0f, 2);
	for (size_t i = 0; i < body.size(); i++)
		hui::ui::text(d.list, context_.fonts.regular, body[i], r.x + 84.0f, r.y + 22.0f + 34.0f + 28.0f + static_cast<float>(i) * 32.0f, 24.0f, k.muted);
}

// The Stream Install that is running
void InstallSection::draw_live(const SectionDraw &d) const {
	if (!live_)
		return;
	const Tokens &k = tokens();
	const dl::Item &it = *live_;
	const Rect c = live_rect();
	const float focus = live_depth_.focused() == 0 ? std::clamp((live_depth_.scale(0) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
	DepthScope scope(d.list, c, live_depth_, 0);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, focus);
	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const float x = c.x + 28.0f, w = c.w - 56.0f - kPlotW - 44.0f;

	// what, and how far
	const std::string right = it.total > 0 ? std::to_string(static_cast<int>(it.percent)) + "%" : std::string();
	const float right_w = right.empty() ? 0.0f : context_.fonts.display.measure(right, 40.0f) + 12.0f;
	hui::ui::text(d.list, semibold, fitted(semibold, it.label + " " + it.title, 30.0f, w - right_w - 20.0f), x, c.y + 50.0f, 30.0f, scope.tint(k.text));
	if (!right.empty())
		hui::ui::text(d.list, context_.fonts.display, right, x + w, c.y + 52.0f, 40.0f, scope.tint(k.accent), Align::right);
	FilamentSpec spec;
	spec.look = it.look;
	spec.fraction = live_fx_.shown;
	spec.phase = live_fx_.phase;
	spec.rate = it.look == dl::Look::Active ? dl::rate_class(it.speed) : 0.0f;
	spec.time = d.time;
	spec.reduced = context_.reduced_motion;
	spec.dim = scope.dim();
	draw_filament_bar(d.list, x, c.y + 82.0f, w, spec);
	const float pace_w = semibold.measure(it.pace, 26.0f);
	hui::ui::text(d.list, regular, fitted(regular, it.metrics, 26.0f, w - pace_w - 20.0f), x, c.y + 130.0f, 26.0f, scope.tint(k.muted));
	hui::ui::text(d.list, semibold, it.pace, x + w, c.y + 130.0f, 26.0f, scope.tint(k.accent), Align::right);

	// what comes next, or that it goes on by itself
	std::string next;
	int waiting = 0;
	for (const dl::Item &other : streams_)
		if (other.raw == "waiting" && waiting++ == 0)
			next = "Next: " + other.title + (other.what.compare(0, 5, "Patch") == 0 ? " (Patch)" : other.what.compare(0, 3, "DLC") == 0 ? " (DLC)" : "");
	if (waiting > 1)
		next += " and " + std::to_string(waiting - 1) + " more";
	if (next.empty())
		next = "It goes on when you close this app or play a game.";
	hui::ui::text(d.list, regular, fitted(regular, next, 24.0f, w - 120.0f), x, c.y + 178.0f, 24.0f, scope.tint(k.muted));
	hui::ui::text(d.list, semibold, "Stop", x + w, c.y + 178.0f, 24.0f, scope.tint(focus > 0.5f ? k.accent : k.muted), Align::right);

	// the last 60 seconds
	const float gx = c.x + c.w - 28.0f - kPlotW;
	const SpeedHistory &history = context_.downloads.history();
	const double peak = history.peak(it.key);
	hui::ui::text(d.list, regular, "Last 60 seconds", gx, c.y + 42.0f, 24.0f, scope.tint(k.muted));
	if (peak > 0.0)
		hui::ui::text(d.list, semibold, "Peak " + format_speed(static_cast<int64_t>(peak)), gx + kPlotW, c.y + 42.0f, 24.0f, scope.tint(k.text), Align::right);
	SparkSpec spark;
	spark.area = {gx, c.y + 58.0f, kPlotW, kLiveH - 58.0f - 24.0f};
	spark.ceiling = ceiling_;
	spark.scroll_s = context_.reduced_motion ? 0.0f : std::min(since_poll_, 1.0f);
	draw_sparkline(d.list, peak > 0.0 ? history.series(it.key) : std::vector<SparkPoint>(), spark);
	if (peak <= 0.0)
		hui::ui::text(d.list, regular, "Measuring the speed...", gx + kPlotW / 2.0f, c.y + 58.0f + spark.area.h * 0.62f, 24.0f, scope.tint(k.muted), Align::center);
}

void InstallSection::draw_strip(const SectionDraw &d) const {
	if (!strip_shown())
		return;
	const Tokens &k = tokens();
	const Rect c = strip_rect();
	const float focus = strip_depth_.focused() == 0 ? std::clamp((strip_depth_.scale(0) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
	DepthScope scope(d.list, c, strip_depth_, 0);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, focus);
	const float x = c.x + 28.0f, w = c.w - 56.0f;
	const int pct = strip_fraction_ < 0.0 ? -1 : static_cast<int>(std::min(100.0, strip_fraction_ * 100.0));
	const std::string right = pct >= 0 ? std::to_string(pct) + "%" : std::string();
	const float right_w = right.empty() ? 0.0f : context_.fonts.display.measure(right, 40.0f) + 12.0f;
	hui::ui::text(d.list, context_.fonts.semibold, fitted(context_.fonts.semibold, strip_title_, 30.0f, w - right_w - 20.0f), x, c.y + 42.0f, 30.0f, scope.tint(k.text));
	if (!right.empty())
		hui::ui::text(d.list, context_.fonts.display, right, x + w, c.y + 44.0f, 40.0f, scope.tint(k.accent), Align::right);
	FilamentSpec spec;
	spec.look = strip_fraction_ < 0.0 ? dl::Look::Indeterminate : dl::Look::Active;
	spec.fraction = strip_fx_.shown;
	spec.phase = strip_fx_.phase;
	spec.rate = strip_fraction_ < 0.0 ? 0.0f : dl::rate_class(25 * 1024 * 1024);
	spec.time = d.time;
	spec.reduced = context_.reduced_motion;
	spec.dim = scope.dim();
	draw_filament_bar(d.list, x, c.y + 70.0f, w, spec);
	const std::string more = strip_more_.empty() ? std::string("Nothing else is waiting.") : strip_more_;
	hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, more, 24.0f, kraken_copy_ ? w : w - 220.0f), x, c.y + 108.0f, 24.0f, scope.tint(k.muted));
	if (!kraken_copy_)
		hui::ui::text(d.list, context_.fonts.semibold, counts_.busy > 1 ? "Cancel all" : "Cancel install", x + w, c.y + 108.0f, 24.0f, scope.tint(focus > 0.5f ? k.accent : k.muted), Align::right);
}

void InstallSection::draw_card(const SectionDraw &d, size_t index, const Rect &c) const {
	const Tokens &k = tokens();
	const Cell &cell = cells_[index];
	const int i = static_cast<int>(index);
	const float focus = depth_.focused() == i ? std::clamp((depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
	DepthScope scope(d.list, c, depth_, i);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	if (scope.dim() > 0.0f)
		d.list.rounded_rect(c, context_.theme.radius_card, Color{0.0f, 0.0f, 0.0f, scope.dim()});
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, focus);

	const Rect box{c.x + 16.0f, c.y + (c.h - kIcon) / 2.0f, kIcon, kIcon};
	if (cell.stream) {
		d.list.rounded_rect(box, 22.0f, mix(k.raised, k.page, scope.dim()));
		draw_stream_glyph(d.list, box.cx(), box.cy(), box.w * 0.46f, scope.tint(k.muted));
	} else {
		draw_picture(d.list, *cell.item, box, 22.0f, scope.dim(), cell.item->removed() || cell.item->state == inst::State::Installed ? 0.62f : 1.0f);
	}

	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const float tx = c.x + 16.0f + kIcon + 22.0f, tw = c.x + c.w - 24.0f - tx;
	const std::string title = cell.stream ? cell.stream->title : inst::title_of(*cell.item);
	const float ty = c.y + 48.0f;
	const float full = semibold.measure(title, 28.0f);
	if (full > tw && focus > 0.9f && !context_.reduced_motion && focus_age_ > 0.8f) {
		const float over = full - tw, speed = 90.0f;
		const float cycle = over / speed + 1.6f;
		const float t = std::fmod(focus_age_ - 0.8f, cycle + 0.8f);
		const float offset = std::min(t * speed, over);
		d.list.push_clip({tx, c.y + 14.0f, tw, 44.0f});
		hui::ui::text(d.list, semibold, title, tx - offset, ty, 28.0f, scope.tint(k.text));
		d.list.pop_clip();
	} else {
		hui::ui::text(d.list, semibold, fitted(semibold, title, 28.0f, tw), tx, ty, 28.0f, scope.tint(k.text));
	}
	hui::ui::text(d.list, regular, fitted(regular, cell.stream ? cell.stream->what : inst::meta_line(*cell.item), 24.0f, tw), tx, c.y + 88.0f, 24.0f, scope.tint(k.muted));

	// row three: the state. A running install shows its filament; an installed one says so in words; the rest a chip and
	// the service's sentence beside it
	const float cy = c.y + 130.0f;
	if (cell.stream) {
		const dl::Item &stream = *cell.stream;
		if (stream.raw == "installed") {
			hui::ui::text(d.list, regular, fitted(regular, "Installed", 24.0f, tw), tx, baseline(cy, 24.0f), 24.0f, scope.tint(k.success));
			return;
		}
		const float chip_w = draw_chip(d.list, tx, cy, stream.label, scope.tint(stream_color(stream)));
		if (stream.active) {
			FilamentSpec spec;
			spec.look = stream.look;
			spec.fraction = static_cast<float>(stream.fraction());
			spec.time = d.time;
			spec.reduced = context_.reduced_motion;
			spec.dim = scope.dim();
			draw_filament_bar(d.list, tx + chip_w + 18.0f, cy, tw - chip_w - 18.0f, spec);
		}
		return;
	}
	const inst::Item &it = *cell.item;
	const double fraction = inst::fraction_of(context_.installs.value(), it);
	const inst::Words words = inst::words_of(it, fraction);
	const bool finished = it.removed() || it.state == inst::State::Installed;
	const Color tone = tone_color(words.tone);
	if (it.busy()) {
		const float chip_w = draw_chip(d.list, tx, cy, words.chip, scope.tint(tone));
		const auto found = fx_.find(it.path);
		CardFx fx;
		if (found != fx_.end())
			fx = found->second;
		FilamentSpec spec;
		spec.look = it.state == inst::State::Installing ? (fraction < 0.0 ? dl::Look::Indeterminate : dl::Look::Active) : dl::Look::Waiting;
		spec.fraction = fx.shown;
		spec.phase = fx.phase;
		spec.rate = it.state == inst::State::Installing && fraction >= 0.0 ? dl::rate_class(25 * 1024 * 1024) : 0.0f;
		spec.time = d.time;
		spec.reduced = context_.reduced_motion;
		spec.dim = scope.dim();
		draw_filament_bar(d.list, tx + chip_w + 18.0f, cy, tw - chip_w - 18.0f, spec);
	} else if (finished) {
		const std::string line = it.cleanup == inst::Cleanup::Kept ? std::string("Installed, files kept") : words.detail;
		hui::ui::text(d.list, regular, fitted(regular, line, 24.0f, tw), tx, baseline(cy, 24.0f), 24.0f, scope.tint(k.success));
	} else {
		const float chip_w = draw_chip(d.list, tx, cy, words.chip, scope.tint(tone));
		const bool says_more = words.chip != "Ready" && !words.detail.empty();
		if (says_more) {
			// an installed-already item says which version; a failure its own sentence; a missing base what to do
			const std::string detail = it.state == inst::State::Failed || it.base_missing || !it.can_install ? words.detail : std::string();
			// a sentence cut to a few letters says nothing: the details panel has it whole
			if (!detail.empty() && tw - chip_w - 14.0f >= 300.0f)
				hui::ui::text(d.list, regular, fitted(regular, detail, 24.0f, tw - chip_w - 14.0f), tx + chip_w + 14.0f, baseline(cy, 24.0f), 24.0f,
				              scope.tint(it.state == inst::State::Failed ? k.danger : k.muted));
		}
	}
}

void InstallSection::draw_grid(const SectionDraw &d) const {
	const float top = grid_top();
	const float bottom = kArea.y + kArea.h;
	const float scroll = scroll_.offset();
	const float x0 = kArea.x - 24.0f, w = kArea.w + 48.0f;
	const int focused = depth_.focused();
	const int n = static_cast<int>(cells_.size());

	auto cards = [&](float y0, float y1) {
		d.list.push_clip({x0, y0, w, y1 - y0});
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < n; i++) {
				if ((i == focused) != (pass == 1))
					continue;
				const Rect c = cell_rect(i);
				if (c.y + c.h < y0 - 24.0f || c.y > y1 + 24.0f)
					continue;
				draw_card(d, static_cast<size_t>(i), c);
			}
		}
		d.list.pop_clip();
	};

	// debrid-manager: Polish P4. A row cut by the edge of the area dissolves over kFadeH: the cards are drawn once and the shell lays
	// the background back over the cut edge (EdgeFade)
	const int rows = (n + 1) / 2;
	const float content_bottom = top + static_cast<float>(rows) * (kCardH + kGapY) - kGapY - scroll;
	const bool fade_top = scroll > 0.5f;
	const bool fade_bottom = content_bottom > bottom + 0.5f;
	cards(fade_top ? top : top - 12.0f, fade_bottom ? bottom : bottom + 6.0f);
	d.fade = EdgeFade{{x0, top, w, bottom - top}, kFadeH, fade_top, fade_bottom};
}

void InstallSection::draw_empty(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const inst::Installs &in = context_.installs.value();
	std::string head, body;
	if (!connected_) {
		head = "The service is not connected";
		body = "Installs appear here when the Debrid Manager service is running.";
	} else if (!in.known) {
		head = d.snapshot.installs.error.empty() ? "Looking for things to install..." : "Could not load what can be installed";
		body = d.snapshot.installs.error.empty() ? "One moment." : d.snapshot.installs.error;
	} else {
		head = "Nothing to install yet";
		body = "What you install shows here, and so does every finished download that can be installed. Press \xE2\x96\xB3 to look again.";
	}
	const Rect card{kArea.x + (kArea.w - 820.0f) / 2.0f, grid_top() + 70.0f, 820.0f, 300.0f};
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(card);
	d.list.circle(card.cx(), card.y + 84.0f, 48.0f, k.accent.with_alpha(0.12f));
	d.list.ring(card.cx(), card.y + 84.0f, 48.0f, 2.0f, k.accent.with_alpha(0.45f));
	draw_section_icon(d.list, context_.fonts, SectionId::Install, card.cx(), card.y + 84.0f, 48.0f, k.accent);
	hui::ui::text(d.list, context_.fonts.display, head, card.cx(), card.y + 190.0f, 40.0f, k.text, Align::center);
	hui::ui::paragraph(d.list, context_.fonts.regular, body, card.cx(), card.y + 236.0f, 26.0f, card.w - 120.0f, 36.0f, k.muted, 2, Align::center);
}

// The panel and what lies behind it, up to where its text goes (the caller pops the transform and the opacity). item: whose art shows
// behind it, if any. How much of the art is in.
float InstallSection::draw_details_panel(const SectionDraw &d, const inst::Item *item) const {
	const Tokens &k = tokens();
	const float a = util::shown(details_amount_);
	DrawList &list = d.overlay;
	const Rect screen{0.0f, 0.0f, kScreenW, kScreenH};

	// debrid-manager: Polish P3. The background goes on the `behind` list, which the frame queues before the glass copy: the panel's glass
	// blurs this (the game's art, or the landscape), not only the screen beneath. The app's landscape, over it the game's art when it
	// has one (it comes in with a slow zoom and then drifts very slowly: core/motion.hpp), then a veil so it is only a mood.
	DrawList &bg = d.behind;
	bg.rounded_rect(screen, 0.0f, k.page.with_alpha(a));
	if (context_.backdrop_texture != 0)
		bg.image(context_.backdrop_texture, screen, cover_uv(context_.backdrop_aspect, kScreenW / kScreenH), Color{1.0f, 1.0f, 1.0f, a});
	float art_mix = 0.0f;   // 0: the landscape alone, 1: the game's art is in
	if (item && item->source == inst::Source::Folder) {
		const Picture art = context_.images.art(item->path);
		if (art.texture != 0) {
			art_mix = smooth01(art_shown_);
			const bool reduced = context_.reduced_motion;
			const float zoom = art_zoom(art_time_, reduced);
			const float spare_x = (zoom - 1.0f) * kScreenW * 0.5f;   // the sideways room the zoom leaves to drift in
			const Rect drawn{screen.x - (zoom - 1.0f) * kScreenW * 0.5f + spare_x * art_drift(art_time_, reduced), screen.y - (zoom - 1.0f) * kScreenH * 0.5f,
			                 kScreenW * zoom, kScreenH * zoom};
			bg.image(art.texture, drawn, cover_uv(art.height > 0 ? static_cast<float>(art.width) / static_cast<float>(art.height) : 1.78f, kScreenW / kScreenH),
			         Color{1.0f, 1.0f, 1.0f, a * art_mix});
		}
	}
	const float veil = kPlainVeil + (kArtVeil - kPlainVeil) * art_mix;
	bg.rounded_rect(screen, 0.0f, Color{0.02f, 0.025f, 0.03f, veil * backing_alpha(a)});

	const Rect P = panel_rect();
	util::push_panel(list, P, a, context_.reduced_motion);
	const hui::ui::Theme &glass = graphite_amber_glass_clear();
	Painter paint(list, context_.fonts, glass, d.glass_texture);
	util::glass_panel(list, paint, glass, P, kPlainCover * (1.0f - art_mix));
	if (art_mix > 0.0f) {
		list.gradient_rect_h(P, glass.radius_card, k.card.with_alpha(kDetailsFrost * art_mix), k.card.with_alpha(0.0f));
		list.bordered_rect(P, glass.radius_card, Color{1.0f, 1.0f, 1.0f, 0.0f}, 1.5f, Color{1.0f, 1.0f, 1.0f, 0.13f * art_mix});   // the edge of the glass
	}
	util::panel_content(list, a);   // the backing leads, the content follows
	return art_mix;
}

// The details of a Stream Install
void InstallSection::draw_stream_details(const SectionDraw &d) const {
	const dl::Item *item = find_stream(details_key_);
	if (!item)
		return;
	const Tokens &k = tokens();
	DrawList &list = d.overlay;
	draw_details_panel(d, nullptr);
	const Rect P = panel_rect();
	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const float x = P.x + 32.0f, w = P.w - 64.0f;
	const Rect box{x, P.y + 32.0f, 148.0f, 148.0f};
	list.rounded_rect(box, 26.0f, k.raised);
	draw_stream_glyph(list, box.cx(), box.cy(), box.w * 0.46f, k.muted);
	const float tx = x + 148.0f + 24.0f, tw = w - 148.0f - 24.0f;
	float y = P.y + 32.0f + 34.0f;
	for (const std::string &line : lines_of(semibold, item->title, 32.0f, tw, 3)) {
		hui::ui::text(list, semibold, line, tx, y, 32.0f, k.text);
		y += 40.0f;
	}
	hui::ui::text(list, regular, fitted(regular, item->what, 24.0f, tw), tx, std::max(y - 4.0f, P.y + 172.0f), 24.0f, k.muted);

	// where it stands, why, and what to do about it
	const dl::Explanation about = dl::explain(*item);
	const Color tone = stream_color(*item);
	y = P.y + 32.0f + 148.0f + 54.0f;
	draw_chip(list, x, y - 8.0f, item->label, tone);
	y += 46.0f;
	const auto lines = [&](const hui::ui::FontRef &font, const std::string &text, float size, Color color) {
		for (const std::string &line : lines_of(font, text, size, w, 5)) {
			hui::ui::text(list, font, line, x, y, size, color);
			y += size + 9.0f;
		}
		if (!text.empty())
			y += 10.0f;
	};
	lines(semibold, about.summary, 26.0f, k.text);
	if (item->questions.empty())
		lines(regular, about.detail, 26.0f, item->failed ? k.danger : k.text);
	for (const std::string &question : item->questions)
		lines(regular, question, 26.0f, k.text);
	lines(regular, about.hint, 24.0f, k.muted);
	y += 14.0f;
	hui::ui::text(list, regular, "File", x, y, 24.0f, k.muted);
	hui::ui::text(list, semibold, fitted(semibold, item->name, 24.0f, w - 100.0f), x + 100.0f, y, 24.0f, k.text);
	y += 50.0f;
	lines(regular, "It is installed while it downloads: no file is saved.", 24.0f, k.muted);

	const std::vector<dl::Action> actions = dl::actions_for(*item, false);
	if (const dl::Action *primary = dl::primary_action(actions)) {
		Painter paint(list, context_.fonts, graphite_amber_glass_clear(), d.glass_texture);
		lit_button(list, paint, action_button(), primary->label, primary->kind == dl::ActionKind::Answer ? ButtonKind::primary : ButtonKind::secondary,
		           Look{d.focused ? 1.0f : 0.0f, 0.0f, false});
	}
	list.pop_transform();
	list.pop_opacity();
}

void InstallSection::draw_details(const SectionDraw &d) const {
	const inst::Item *item = find(details_key_);
	if (!item)
		return draw_stream_details(d);
	const Tokens &k = tokens();
	DrawList &list = d.overlay;
	draw_details_panel(d, item);
	const Rect P = panel_rect();
	Painter paint(list, context_.fonts, graphite_amber_glass_clear(), d.glass_texture);
	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const float x = P.x + 32.0f, w = P.w - 64.0f;
	const inst::Installs &in = context_.installs.value();
	const inst::Words words = inst::words_of(*item, inst::fraction_of(in, *item));
	const Color tone = tone_color(words.tone);

	// the picture, the title and what it is
	draw_picture(list, *item, {x, P.y + 32.0f, 148.0f, 148.0f}, 26.0f, 0.0f, 1.0f);
	const float tx = x + 148.0f + 24.0f, tw = w - 148.0f - 24.0f;
	float y = P.y + 32.0f + 34.0f;
	for (const std::string &line : lines_of(semibold, inst::title_of(*item), 32.0f, tw, 3)) {
		hui::ui::text(list, semibold, line, tx, y, 32.0f, k.text);
		y += 40.0f;
	}
	{
		// what it is, then its version and size, each on its own line: they do not fit one beside the picture
		std::string second = item->version;
		if (item->size > 0)
			second += (second.empty() ? "" : kDot) + format_bytes(item->size);
		float my = std::max(y - 4.0f, P.y + 32.0f + 148.0f - 8.0f - (second.empty() ? 0.0f : 32.0f));
		hui::ui::text(list, regular, fitted(regular, inst::kind_label(*item), 24.0f, tw), tx, my, 24.0f, k.muted);
		if (!second.empty())
			hui::ui::text(list, regular, fitted(regular, second, 24.0f, tw), tx, my + 32.0f, 24.0f, k.muted);
	}

	// how it stands: a chip and the service's sentence, but not the same thing twice (Ready, then "Ready to add to your library")
	y = P.y + 32.0f + 148.0f + 54.0f;
	{
		const auto lower = [](std::string t) {
			for (char &c : t)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return t;
		};
		const std::string word = lower(words.chip.substr(0, words.chip.find(' ')));
		const bool repeats = item->removed() || lower(words.detail).compare(0, word.size(), word) == 0;
		const bool show_chip = !repeats || item->busy();     // a running install keeps its chip: it carries the percentage
		const bool show_detail = !repeats || !item->busy();
		if (show_chip) {
			draw_chip(list, x, y - 8.0f, words.chip, tone);
			y += 38.0f;
		}
		if (show_detail)
			for (const std::string &line : lines_of(semibold, words.detail, 28.0f, w, 3)) {
				hui::ui::text(list, semibold, line, x, y + 20.0f, 28.0f, tone);
				y += 36.0f;
			}
	}
	y += 8.0f;
	if (!words.hint.empty())
		for (const std::string &line : lines_of(regular, words.hint, 24.0f, w, 3)) {
			hui::ui::text(list, regular, line, x, y + 16.0f, 24.0f, k.muted);
			y += 32.0f;
		}

	// the facts
	y += 14.0f;
	const auto fact = [&](const char *name, const std::string &value) {
		if (value.empty())
			return;
		hui::ui::text(list, regular, name, x, y + 24.0f, 24.0f, k.muted);
		hui::ui::text(list, semibold, fitted(semibold, value, 26.0f, w - 200.0f), x + 200.0f, y + 25.0f, 26.0f, k.text);
		y += 42.0f;
	};
	fact("Title ID", item->title_id);
	fact("Version", item->version);
	fact("Size", item->size > 0 ? format_bytes(item->size) : std::string());
	if (item->folder_or_image())
		fact("Goes to", last_drive().empty() ? std::string() : drive_name(last_drive()));
	else
		fact("Installed by", item->via == "console" ? "The console's installer" : "ShadowMountPlus");
	if (item->job_id > 0)
		fact("Download", "No. " + std::to_string(item->job_id));

	// what happens to the downloaded files (an installed item says it above, in the state's own sentence)
	if (!item->removed() && item->state != inst::State::Installed) {
		y += 20.0f;
		const std::string files = in.settings.delete_after_install ? "The downloaded files are deleted once the installation is confirmed."
		                                                          : "The downloaded files are kept.";
		for (const std::string &line : lines_of(regular, files, 24.0f, w, 3)) {
			hui::ui::text(list, regular, line, x, y + 20.0f, 24.0f, k.muted);
			y += 32.0f;
		}
	}

	// the one button, and why there is none when there is none
	const inst::Action action = inst::action_for(*item);
	const Rect b = action_button();
	if (action.kind == inst::ActionKind::None || !action.enabled) {
		const std::vector<std::string> why = lines_of(regular, action.reason, 24.0f, w, 3);
		float wy = b.y + b.h - 32.0f * static_cast<float>(why.size()) - 8.0f;
		for (const std::string &line : why) {
			hui::ui::text(list, regular, line, x, wy + 18.0f, 24.0f, k.muted);
			wy += 32.0f;
		}
	}
	if (action.kind != inst::ActionKind::None)
		lit_button(list, paint, b, action.label, action.kind == inst::ActionKind::Cancel ? ButtonKind::secondary : ButtonKind::primary, Look{d.focused ? 1.0f : 0.0f, 0.0f, !action.enabled});
	list.pop_transform();
	list.pop_opacity();
}

void InstallSection::draw_picker(const SectionDraw &d) const {
	const inst::Item *item = find(pick_key_);
	if (!item)
		return;
	const Tokens &k = tokens();
	const float a = util::shown(pick_amount_);
	DrawList &list = d.overlay;
	util::veil(list, a);
	const int rows = std::max(1, std::min<int>(kDriveRows, static_cast<int>(dest_.drives.size())));
	const Rect r = pick_panel(rows);
	const float x = r.x + 40.0f, w = r.w - 80.0f;
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	util::glass_panel(list, paint, context_.glass_theme, r, 0.94f);
	util::panel_content(list, a);   // the backing leads, the content follows
	hui::ui::text(list, context_.fonts.display, item->kind == inst::Kind::Unknown || item->source == inst::Source::Image ? "Add to your library" : "Add to your library", x, r.y + 68.0f, 36.0f, k.text);
	hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, inst::title_of(*item), 28.0f, w), x, r.y + 112.0f, 28.0f, k.text);
	const std::string need = item->size > 0 ? "Needs about " + format_bytes(inst::room_needed(item->size)) + " free: its size, 5% more and 1 GB to spare." : std::string("Choose where it goes.");
	hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, need, 24.0f, w), x, r.y + 150.0f, 24.0f, k.muted);

	if (dest_loading_ || !dest_error_.empty() || dest_.drives.empty()) {
		hui::ui::text(list, context_.fonts.regular, dest_loading_ ? "Looking for drives..." : (dest_error_.empty() ? "No drive is available." : dest_error_), x, r.y + 214.0f, 26.0f,
		              dest_loading_ ? k.muted : k.danger);
	} else {
		const int total = static_cast<int>(dest_.drives.size());
		// the focus pill under the rows
		const Rect p = pick_pill_.value();
		list.shadow({p.x, p.y + 4.0f, p.w, p.h}, 16.0f, 16.0f, k.accent.with_alpha(0.25f));
		list.rounded_rect(p, 16.0f, k.accent);
		for (int v = 0; v < rows; v++) {
			const int i = pick_top_ + v;
			if (i >= total)
				break;
			const inst::Drive &drive = dest_.drives[static_cast<size_t>(i)];
			const Rect row = pick_row(v, rows);
			const float under = smooth01(1.0f - std::fabs(p.cy() - row.cy()) / 60.0f);
			const bool room = item->size <= 0 || inst::fits(drive, item->size);
			const Color ink = mix(k.text, k.accent_text, under);
			const Color sub = mix(k.muted, k.accent_text.with_alpha(0.8f), under);
			hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, drive.label, 28.0f, 400.0f), row.x + 24.0f, row.y + 33.0f, 28.0f, ink);
			std::string free = format_bytes(drive.free) + " free of " + format_bytes(drive.total);
			hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, free, 24.0f, 420.0f), row.x + 24.0f, row.y + 62.0f, 24.0f, sub);
			float rx = row.x + row.w - 22.0f;
			if (!room) {
				const std::string t = "Not enough room";
				const float cw = context_.fonts.semibold.measure(t, 24.0f) + 30.0f;
				draw_chip(list, rx - cw, row.cy(), t, mix(k.danger, k.accent_text, under));
				rx -= cw + 10.0f;
			} else if (drive.path == dest_.selected) {
				const std::string t = "Last used";
				const float cw = context_.fonts.semibold.measure(t, 24.0f) + 30.0f;
				draw_chip(list, rx - cw, row.cy(), t, mix(k.accent, k.accent_text, under));
				rx -= cw + 10.0f;
			}
		}
		if (total > rows) {
			const std::string more = std::to_string(pick_top_ + 1) + " to " + std::to_string(std::min(total, pick_top_ + rows)) + " of " + std::to_string(total) + " drives";
			hui::ui::text(list, context_.fonts.regular, more, r.x + r.w - 40.0f, r.y + r.h - 22.0f, 24.0f, k.muted, Align::right);
		}
	}
	list.pop_transform();
	list.pop_opacity();
}

void InstallSection::draw_prompt(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(prompt_amount_);
	const inst::Prompt &p = flow_.prompt();
	DrawList &list = d.overlay;
	util::veil(list, a);
	const float w = 900.0f, inner = w - 80.0f;
	const inst::Item *item = p.about_all ? nullptr : find(details_key_.empty() ? focus_key_ : details_key_);
	const std::string subject = item ? inst::title_of(*item) : p.subject;
	const std::vector<std::string> head_lines = lines_of(context_.fonts.display, p.heading, 36.0f, inner, 2);
	const std::vector<std::string> body_lines = context_.fonts.regular.font->wrap(p.body, 26.0f, inner);
	const float h = 70.0f + 44.0f * static_cast<float>(head_lines.size()) + 12.0f + 36.0f * static_cast<float>(body_lines.size()) + 26.0f + 64.0f + 40.0f;
	const Rect r{(kScreenW - w) / 2.0f, (kScreenH - h) / 2.0f - 20.0f, w, h};
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	util::glass_panel(list, paint, context_.glass_theme, r, 0.94f);
	util::panel_content(list, a);   // the backing leads, the content follows
	const float x = r.x + 40.0f;
	float y = r.y + 70.0f;
	for (const std::string &line : head_lines) {
		hui::ui::text(list, context_.fonts.display, line, x, y, 36.0f, k.text);
		y += 44.0f;
	}
	y += 2.0f;
	if (!subject.empty()) {
		hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, subject, 28.0f, inner), x, y, 28.0f, k.text);
		y += 10.0f;
	}
	for (const std::string &line : body_lines) {
		y += 36.0f;
		hui::ui::text(list, context_.fonts.regular, line, x, y, 26.0f, k.muted);
	}
	const float by = r.y + r.h - 40.0f - 64.0f;
	const float yw = std::max(220.0f, context_.fonts.semibold.measure(p.yes, 26.0f) + 64.0f);
	const float nw = std::max(220.0f, context_.fonts.semibold.measure(p.no, 26.0f) + 64.0f);
	if (p.danger) {
		// what cannot be undone: the destructive choice is outlined in danger and fills when chosen, the safe one is the ordinary button
		const Rect yes{x, by, yw, 64.0f};
		const bool yes_on = flow_.focus() == 0;
		list.bordered_rect(yes, context_.glass_theme.radius, yes_on ? k.danger : k.danger.with_alpha(0.10f), 1.5f, k.danger.with_alpha(yes_on ? 1.0f : 0.6f));
		hui::ui::text(list, context_.fonts.semibold, p.yes, yes.cx(), baseline(yes.cy(), 26.0f), 26.0f, yes_on ? k.accent_text : k.danger, Align::center);
		paint.focus_ring(yes, context_.glass_theme.radius, yes_on ? 1.0f : 0.0f);
		lit_button(list, paint, {x + yw + 20.0f, by, nw, 64.0f}, p.no, ButtonKind::primary, Look{flow_.focus() == 1 ? 1.0f : 0.0f, 0.0f, false});
	} else {
		lit_button(list, paint, {x, by, yw, 64.0f}, p.yes, ButtonKind::primary, Look{flow_.focus() == 0 ? 1.0f : 0.0f, 0.0f, false});
		lit_button(list, paint, {x + yw + 20.0f, by, nw, 64.0f}, p.no, ButtonKind::secondary, Look{flow_.focus() == 1 ? 1.0f : 0.0f, 0.0f, false});
	}
	list.pop_transform();
	list.pop_opacity();
}

void InstallSection::draw(const SectionDraw &d) const {
	const float under = std::max(pick_amount_, prompt_amount_);
	d.list.push_opacity(1.0f - util::kUnderFade * smooth01(under));
	draw_header(d);
	draw_banner(d);
	draw_live(d);
	draw_strip(d);
	if (!cells_.empty())
		draw_grid(d);
	else if (!live_)
		draw_empty(d);
	d.list.pop_opacity();
	if (details_amount_ > 0.005f)
		draw_details(d);
	if (pick_amount_ > 0.005f)
		draw_picker(d);
	if (prompt_amount_ > 0.005f)
		draw_prompt(d);
}

std::unique_ptr<Section> make_install_section(SectionContext &context) { return std::make_unique<InstallSection>(context); }

} // namespace dm::ui
