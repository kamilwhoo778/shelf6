// Debrid Manager - the Downloads screen. See downloads_section.hpp for what it does; core/downloads.hpp holds what it
// knows and core/downloads_monitor.hpp the history it draws. This file draws and takes the pad.
//
// Layout (the content area is 1368 x 790 at 456,142):
//   header      the status line on the left; the Active and Needs attention filters and Clear finished on the right
//   list        800 px wide cards, 116 px tall (148 with a note line), scrolled by a Scroller; the focused card lifts
//   panel       544 px on the right: the focused transfer's speed, ETA, 60 s sparkline, destination and note
//   menu        a small glass menu under the header with the card's actions
//   confirm     a centred glass dialog with the web page's words for Cancel and Stop
//   password    a glass panel along the bottom with the kit's on-screen keyboard
#include "downloads_section.hpp"

#include "depth.hpp"
#include "filament.hpp"
#include "folder_picker.hpp"
#include "../core/download_settings.hpp"
#include "../core/question.hpp"
#include "icons.hpp"
#include "sounds.hpp"
#include "space_dialog.hpp"
#include "theme.hpp"
#include "light_draw.hpp"
#include "ui_util.hpp"
#include "ui/components/keyboard.hpp"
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
using util::glass_panel;

namespace {

constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};   // App::content_rect(); update() is not handed it
constexpr float kHeaderH = 92.0f;   // debrid-manager: smart space: 76 before the line of free space under the status
constexpr float kListW = 800.0f;
constexpr float kPanelGap = 24.0f;
constexpr float kCardGap = 12.0f;
constexpr float kCardH = 124.0f;
constexpr float kNoteH = 32.0f;
constexpr float kFadeH = 40.0f;
constexpr float kScreenW = hui::gfx::kVirtualWidth, kScreenH = hui::gfx::kVirtualHeight;

// debrid-manager: Task 8. Move (Choose another folder) opens the folder picker (folder_picker.hpp), as the web page's moveJob does.
constexpr bool kFolderPicker = true;

// debrid-manager: the web page asks (confirm()) before Cancel and before stopping a running Stream Install, and
// nowhere else: Remove from list and Clear finished only take entries off the list, saved files stay. Set these to
// true to ask there too.
constexpr bool kConfirmRemove = false;
constexpr bool kConfirmClear = false;

const char *const kDot = "  \xC2\xB7  ";

float baseline(float cy, float size) { return cy + size * 0.36f; }

constexpr float kUnderFade = 0.82f;   // debrid-manager: Task 8: how far the section dims behind the folder picker's glass (ui_util.hpp)

float smooth01(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

std::string fitted(const hui::ui::FontRef &font, const std::string &text, float size, float width) { return font.font->fit(text, size, width); }

// A name in at most `max_lines` lines. Names are often one long token ("The.Long.Name-GROUP"), so a line also breaks
// after . - _ / and, failing that, inside a word; the last line ends in an ellipsis when text is left over.
std::vector<std::string> wrap_name(const hui::ui::FontRef &font, const std::string &text, float size, float width, size_t max_lines) {
	std::vector<std::string> lines;
	std::string line;
	size_t last_break = std::string::npos, i = 0;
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
		std::string rest;
		for (size_t k = max_lines - 1; k < lines.size(); k++)
			rest += lines[k];
		lines.resize(max_lines);
		lines.back() = font.font->fit(rest + " ", size, width);
		if (font.measure(rest, size) > width && lines.back().find("...") == std::string::npos)
			lines.back() = font.font->fit(rest + "...", size, width);
	}
	return lines;
}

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

bool has_suffix(const std::string &s, const char *suffix) {
	const std::string end(suffix);
	if (s.size() < end.size())
		return false;
	for (size_t i = 0; i < end.size(); i++)
		if (std::tolower(static_cast<unsigned char>(s[s.size() - end.size() + i])) != end[i])
			return false;
	return true;
}

// debrid-manager: Polish P3. The one glass_panel lives in ui_util.hpp (kit/ui_util.hpp)
// What kind of thing a row is, drawn small: a package, an archive, a Stream Install (a package with a play mark), a file
void draw_kind_glyph(DrawList &l, const dl::Item &it, float cx, float cy, Color c) {
	const bool archive = has_suffix(it.name, ".rar") || has_suffix(it.name, ".zip") || has_suffix(it.name, ".7z") ||
	                     it.name.find(".part") != std::string::npos;
	if (it.install) {
		l.bordered_rect({cx - 21.0f, cy - 18.0f, 42.0f, 36.0f}, 7.0f, c.with_alpha(0.16f), 2.5f, c);
		l.triangle({cx - 7.0f, cy - 8.0f, 16.0f, 16.0f}, c, 0.0f, 1.5708f);
	} else if (archive) {
		for (int i = 0; i < 3; i++)
			l.rounded_rect({cx - 20.0f + static_cast<float>(i) * 3.0f, cy - 18.0f + static_cast<float>(i) * 12.0f, 40.0f - static_cast<float>(i) * 6.0f, 9.0f}, 4.0f,
			               c.with_alpha(i == 0 ? 0.95f : 0.65f));
	} else if (has_suffix(it.name, ".pkg") || it.name.find(".pkg") != std::string::npos) {
		l.bordered_rect({cx - 21.0f, cy - 18.0f, 42.0f, 36.0f}, 7.0f, c.with_alpha(0.16f), 2.5f, c);
		l.line(cx - 21.0f, cy - 5.0f, cx + 21.0f, cy - 5.0f, 2.5f, c);
		l.line(cx, cy - 18.0f, cx, cy - 5.0f, 2.5f, c);
	} else {
		l.bordered_rect({cx - 16.0f, cy - 21.0f, 32.0f, 42.0f}, 6.0f, c.with_alpha(0.16f), 2.5f, c);
		l.line(cx - 8.0f, cy - 3.0f, cx + 8.0f, cy - 3.0f, 2.5f, c);
		l.line(cx - 8.0f, cy + 8.0f, cx + 8.0f, cy + 8.0f, 2.5f, c);
	}
}

// The visual state of one card between frames
struct CardFx {
	float shown = 0.0f;   // the fraction as drawn: eases toward the service's number between its answers
	float phase = 0.0f;   // pixels the shimmer has travelled
	float settle = 0.0f;  // Done: 0 as it completes, 1 once settled
};

float item_height(const dl::Item &it) { return kCardH + (it.note.empty() ? 0.0f : kNoteH); }

} // namespace

class DownloadsSection final : public Section {
public:
	explicit DownloadsSection(SectionContext &context) : context_(context), picker_(context), space_(context), settings_(context.results) {
		keys_.style.theme = keyboard_theme(context_.theme);
		keys_.style.bindings = hui::ui::KeyboardBindings::standard();
		keys_.style.panel = false;
		keys_.style.exits.up = true;
		keys_.style.max_length = 128;
		keys_.style.entrance_step = 0.0f;
		keys_.set_bounds({pass_panel().cx() - 520.0f, pass_panel().y + 176.0f, 1040.0f, 364.0f});
		keys_.on_text = [this](std::string_view s) { pass_text_ += std::string(s); };
		keys_.on_backspace = [this] { pop_character(pass_text_); };
		bar_depth_.resize(3);
	}

	SectionId id() const override { return SectionId::Downloads; }

	void enter() override {
		close_layers();
		asked_ready_ = false;
		bar_ = -1;
		cell_ = 0;
		focus_key_.clear();
		filter_ = dl::Filter::All;
		rebuild();
	}
	void leave() override { close_layers(); }

	bool focusable() const override { return connected_ && (!rows_.empty() || filter_ != dl::Filter::All || counts_.total > 0); }
	bool dialog_open() const override {
		return menu_open_ || confirm_open_ || pass_open_ || menu_amount_ > 0.02f || confirm_amount_ > 0.02f || pass_amount_ > 0.02f || picker_.visible() ||
		       space_.visible() || space_asking_;
	}
	// A question, the menu, the password keyboard, the folder picker or the drive offer is open (as the pad sees it, not as it fades)
	bool another_question_open() const { return menu_open_ || confirm_open_ || pass_open_ || picker_.is_open() || space_.is_open() || space_asking_; }
	bool wants_rail() const override { return want_rail_; }
	std::span<const Hint> hints(bool) const override { return hints_; }
	Rect focus_rect() const override { return focus_rect_; }

	// Triangle from the rail: Clear finished, the same flow as in the list, whatever the list's own focus (Square is "More" for an item)
	RailFacts rail_facts() const override {
		RailFacts facts;
		facts.clear_finished = connected_ && counts_.finished > 0 && !dialog_open();
		return facts;
	}
	RailResult run_rail_action(RailAction action, hui::ui::Feedback &fb) override {
		if (action != RailAction::ClearFinished || !rail_facts().clear_finished)
			return RailResult::None;
		return clear_finished(fb) ? RailResult::NeedsFocus : RailResult::Done;
	}

	bool back() override {
		if (picker_.is_open())
			return picker_.back();
		if (space_.is_open())
			return space_.back();
		if (space_asking_) {
			space_asking_ = false;   // the service's answer, when it comes, is dropped
			return true;
		}
		if (confirm_open_) {
			confirm_open_ = false;
			return true;
		}
		if (menu_open_) {
			menu_open_ = false;
			return true;
		}
		if (pass_open_) {
			close_password();
			return true;
		}
		return dialog_open();
	}

	void update(const SectionFrame &f) override;
	void draw(const SectionDraw &d) const override;

private:
	// ---- geometry ----
	static Rect list_area() { return {kArea.x, kArea.y + kHeaderH, kListW, kArea.h - kHeaderH}; }
	static Rect panel_rect() { return {kArea.x + kListW + kPanelGap, kArea.y + kHeaderH, kArea.w - kListW - kPanelGap, kArea.h - kHeaderH}; }
	static Rect menu_panel(size_t rows) { return {kArea.x + kArea.w - 460.0f, kArea.y + kHeaderH + 8.0f, 460.0f, 32.0f + static_cast<float>(rows) * 64.0f}; }
	static Rect menu_row(size_t i, size_t rows) {
		const Rect r = menu_panel(rows);
		return {r.x + 16.0f, r.y + 16.0f + static_cast<float>(i) * 64.0f, r.w - 32.0f, 60.0f};
	}
	static Rect pass_panel() { return {kArea.x, kArea.y + kArea.h + 14.0f - 560.0f, kArea.w, 560.0f}; }

	struct Header {
		Rect pill;      // Clear finished
		Rect chip[2];   // Active, Needs attention
		float status_right = 0.0f;
	};
	Header header() const;

	float card_top(size_t i) const { return tops_[i]; }
	Rect card_rect(size_t i) const {
		const Rect a = list_area();
		return {a.x, a.y + tops_[i] - scroll_.offset(), kListW, item_height(rows_[i])};
	}

	// ---- state ----
	void rebuild();
	void apply_filter();
	void close_layers() {
		menu_open_ = confirm_open_ = false;
		close_password();
		if (picker_.is_open())
			picker_.back();
		space_.close();
		space_asking_ = false;
	}
	void close_password() {
		pass_open_ = false;
		std::fill(pass_text_.begin(), pass_text_.end(), '\0');
		pass_text_.clear();
		pass_show_ = false;
	}
	const dl::Item *find(const std::string &key) const {
		for (const dl::Item &it : all_)
			if (it.key == key)
				return &it;
		return nullptr;
	}
	// something in this finished job can be installed on the console now (the Install action then shows)
	bool installable(const dl::Item &item) const { return !item.install && item.phase == dl::Phase::Done && context_.installs.job_installable(item.id); }
	const dl::Item *focused_item() const { return cell_ >= 0 && static_cast<size_t>(cell_) < rows_.size() ? &rows_[static_cast<size_t>(cell_)] : nullptr; }

	void run(const dl::Action &action, const dl::Item &item, hui::ui::Feedback &fb);
	bool clear_finished(hui::ui::Feedback &fb);
	void send(Request request);
	void ask_delete(const dl::Item &item, hui::ui::Feedback &fb);
	void send_delete(const dl::Item &item);
	void open_menu(const dl::Item &item, hui::ui::Feedback &fb);
	void open_password(const dl::Item &item);
	// debrid-manager: Task 8. The picker starts at the default folder, as the web page's moveJob does; the folder it chooses is where
	// the file goes, and (as the web page does) the new default for downloads that start next.
	void choose_folder(const dl::Item &item) {
		move_key_ = item.key;
		menu_open_ = false;
		const std::string start = context_.source.snapshot()->status.value.str("default_folder");
		picker_.open(start, "Move to");
	}
	// debrid-manager: smart space. A job that stopped for room: ask the service which other drives hold it (the same accounting as
	// every download), then offer them (space_dialog.hpp); "Choose a folder..." is the picker above
	void choose_drive(const dl::Item &item, hui::ui::Feedback &fb);
	void drives_answered(const std::string &key, uint64_t asked, const ActionResult &result);

	void input_list(const SectionFrame &f);
	void input_menu(const SectionFrame &f);
	void input_confirm(const SectionFrame &f);
	void input_password(const SectionFrame &f);
	void build_hints();

	// ---- drawing ----
	void draw_header(const SectionDraw &d) const;
	void draw_pill(const SectionDraw &d, const Rect &r, Button glyph, const std::string &text, float alpha) const;
	void draw_cards(const SectionDraw &d) const;
	void draw_card(const SectionDraw &d, size_t index, const Rect &c) const;
	void draw_panel(const SectionDraw &d) const;
	void draw_empty(const SectionDraw &d, const Snapshot &snapshot) const;
	void draw_menu(const SectionDraw &d) const;
	void draw_confirm(const SectionDraw &d) const;
	void draw_password(const SectionDraw &d) const;
	float draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const;
	Color state_color(const dl::Item &it) const;

	SectionContext &context_;
	bool connected_ = false;
	bool want_rail_ = false;
	float time_ = 0.0f;
	float since_poll_ = 0.0f;          // seconds since the newest answer: the sparkline slides by it
	uint64_t revision_ = ~0ull;

	// the data, rebuilt when an answer arrives or the filter changes
	std::vector<dl::Item> all_;        // the service's order
	std::vector<dl::Item> ordered_;    // the web page's order
	std::vector<dl::Item> rows_;       // ordered_, filtered
	dl::Counts counts_;
	dl::Filter filter_ = dl::Filter::All;
	std::vector<float> tops_;
	bool asked_ready_ = false;
	std::set<std::string> asked_;      // failed jobs the user was asked about (web state.asked)

	// focus
	int cell_ = 0;
	std::string focus_key_, last_focus_;
	int bar_ = -1;                     // -1 the list; 0 Active, 1 Needs attention, 2 Clear finished
	int bar_last_ = 0;
	FocusDepth depth_, bar_depth_;
	hui::ui::Scroller scroll_;
	float focus_age_ = 0.0f;
	Rect focus_rect_;
	std::vector<Hint> hints_;
	std::map<std::string, CardFx> fx_;
	double ceiling_ = 1048576.0;
	std::string ceiling_key_;

	// the actions menu
	bool menu_open_ = false;
	Presence menu_amount_;
	std::string menu_key_;
	std::vector<dl::Action> menu_actions_;
	int menu_focus_ = 0;
	hui::ui::SpringRect menu_pill_;

	// Delete downloaded files: the service is asked what it would take (and gives the token of that), then the question names it
	QuestionGate gate_;                // the service has been asked what a deletion would take, the answer is not in yet: nothing else opens meanwhile
	std::string delete_token_;         // what the open question is about: the delete carries it, and is refused if the files changed
	bool delete_cue_ = false;          // the question just opened: the sound plays on the next frame
	uint64_t installs_revision_ = ~0ull;   // the Install list's answer the "Deleting..." chips come from

	// the confirmation
	bool confirm_open_ = false;
	uint32_t service_epoch_ = 0;       // the service's start the dialogs' job keys belong to
	Presence confirm_amount_;
	std::string confirm_key_;
	dl::Action confirm_action_;
	QuestionFocus confirm_focus_;      // whenever a question opens or another takes its place it is on the safe choice

	// the password
	bool pass_open_ = false;
	Presence pass_amount_;
	std::string pass_key_, pass_name_, pass_why_;
	std::string pass_text_;
	bool pass_show_ = false;
	int pass_zone_ = 0;                // 0 the keyboard, 1 the Show / Cancel chips
	int pass_chip_ = 0;
	hui::ui::Keyboard keys_;

	// debrid-manager: Task 8: the folder picker of Move
	FolderPicker picker_;
	// debrid-manager: smart space: the question of which drive a job that ran out of room goes to
	SpaceDialog space_;
	bool space_asking_ = false;        // the service has been asked which drives hold it, the answer is not in yet
	uint64_t space_asked_ = 0;         // that request's id
	std::string space_key_;            // the job it is about
	std::string space_line_;           // "Internal storage: 412 GB free now, 179 GB after the queue"
	SettingsStore settings_;
	std::string move_key_;
};

// ---------- data ----------

void DownloadsSection::apply_filter() {
	rows_.clear();
	for (const dl::Item &it : ordered_)
		if (dl::matches(it, filter_))
			rows_.push_back(it);
	tops_.assign(rows_.size(), 0.0f);
	float y = 0.0f;
	for (size_t i = 0; i < rows_.size(); i++) {
		tops_[i] = y;
		y += item_height(rows_[i]) + kCardGap;
	}
}

void DownloadsSection::rebuild() {
	all_ = context_.downloads.items();
	// the jobs whose downloaded files the service is deleting now (its list of deletions, polled with the Install list)
	for (dl::Item &it : all_)
		if (!it.install && context_.installs.job_deleting(it.id)) {
			it.deleting = true;
			it.label = "Deleting...";
			it.tone = Tone::Busy;
		}
	installs_revision_ = context_.installs.revision();
	counts_ = dl::counts_of(all_);
	ordered_ = dl::ordered(all_);
	apply_filter();
	revision_ = context_.downloads.revision();
	since_poll_ = 0.0f;
}

DownloadsSection::Header DownloadsSection::header() const {
	Header h;
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float cy = kArea.y + 34.0f;
	const float right = kArea.x + kArea.w;
	const float pill_w = 18.0f + hui::ui::button_width(Button::triangle, 34.0f) + 12.0f + font.measure("Clear finished", 24.0f) + 22.0f;
	h.pill = {right - pill_w, cy - 26.0f, pill_w, 52.0f};
	const char *labels[2] = {"Active", "Needs attention"};
	float x = h.pill.x - 14.0f;
	for (int i = 1; i >= 0; i--) {
		const float w = font.measure(labels[i], 24.0f) + 38.0f;
		x -= w;
		h.chip[i] = {x, cy - 22.0f, w, 44.0f};
		x -= 10.0f;
	}
	h.status_right = x;
	return h;
}

// ---------- actions ----------

void DownloadsSection::send(Request request) {
	ToastQueue &toasts = context_.toasts;
	context_.results.submit(std::move(request), [&toasts](const ActionResult &r) {
		if (!r.reply.ok)
			toasts.push(r.reply.error.empty() ? "That did not work." : r.reply.error, ToastKind::Error, 6.0f);
	});
}

// Delete downloaded files: first the service says what that would take (the files, the bytes, the downloads that share the folder),
// and the question names exactly that
void DownloadsSection::ask_delete(const dl::Item &item, hui::ui::Feedback &fb) {
	if (!gate_.begin_preview()) {
		context_.toasts.push("Wait a moment: the service is still checking what would be deleted.", ToastKind::Info, 4.0f);
		return;   // the last one is still being measured
	}
	fb.play(Cue::select);
	const std::string key = item.key, name = item.name;
	const uint32_t epoch = context_.downloads.service_epoch();
	const std::vector<const inst::Item *> listed = context_.installs.items_of_job(item.id);
	const inst::GameState listed_state = inst::game_state_of(listed);
	context_.results.submit(dl::delete_preview_request(item), [this, key, name, epoch, listed_state](const ActionResult &r) {
		gate_.end_preview();
		const inst::DeletePreview scope = inst::parse_delete_preview(r.reply.json);
		if (!r.reply.ok || !scope.valid) {
			context_.toasts.push(inst::failure_text(r.reply), ToastKind::Error, 7.0f);
			return;
		}
		if (epoch != context_.downloads.service_epoch() || !find(key))
			return;   // the service restarted, or the job is gone: the question would be about something else
		if (!QuestionGate::may_show(another_question_open())) {
			// the password keyboard, the folder picker or another question opened meanwhile: this one does not open over it
			context_.toasts.push("Ask again to delete these files.", ToastKind::Info, 5.0f);
			return;
		}
		dl::Action ask;
		ask.kind = dl::ActionKind::DeleteFiles;
		ask.danger = true;
		ask.confirm = true;
		ask.heading = "Delete downloaded files?";
		ask.body = inst::delete_question(name, scope, listed_state);
		ask.yes = "Delete";
		ask.no = "Keep";
		delete_token_ = scope.token;
		confirm_open_ = true;
		confirm_key_ = key;
		confirm_action_ = ask;
		confirm_focus_.opened();
		delete_cue_ = true;
	});
}

// Delete downloaded files, once it was confirmed: with the token of the question, so the service refuses when the files changed since.
// It answers at once that it took the deletion (the job shows "Deleting..."), and how it went arrives with the list (a toast)
void DownloadsSection::send_delete(const dl::Item &item) {
	ToastQueue &toasts = context_.toasts;
	DataSource &source = context_.source;
	Navigation &navigation = context_.navigation;
	context_.results.submit(dl::request_for(item, dl::ActionKind::DeleteFiles, delete_token_), [&toasts, &source, &navigation](const ActionResult &r) {
		if (r.reply.ok) {
			navigation.delete_accepted(inst::delete_key(r.reply.json.integer("epoch"), r.reply.json.integer("id")));
			source.refresh();   // the list is read again at once
		} else {
			toasts.push(inst::delete_failure_text(r.reply), ToastKind::Error, 7.0f);
		}
	});
	delete_token_.clear();
}

void DownloadsSection::open_menu(const dl::Item &item, hui::ui::Feedback &fb) {
	if (!gate_.may_open()) {
		context_.toasts.push("Wait a moment: the service is still checking what would be deleted.", ToastKind::Info, 4.0f);
		fb.play(Cue::error);
		return;   // nothing else is asked while the service measures what a deletion would take
	}
	menu_actions_ = dl::actions_for(item, kFolderPicker, installable(item));
	if (menu_actions_.empty())
		return;
	menu_open_ = true;
	menu_key_ = item.key;
	menu_focus_ = 0;
	for (size_t i = 0; i < menu_actions_.size(); i++)
		if (menu_actions_[i].primary)
			menu_focus_ = static_cast<int>(i);
	menu_pill_.snap(menu_row(static_cast<size_t>(menu_focus_), menu_actions_.size()));
	fb.play(Cue::modal_open);
}

void DownloadsSection::open_password(const dl::Item &item) {
	pass_open_ = true;
	pass_key_ = item.key;
	pass_name_ = item.name;
	pass_why_ = item.note.empty() ? "The archive needs a password" : item.note;
	pass_text_.clear();
	pass_show_ = false;
	pass_zone_ = 0;
	pass_chip_ = 0;
	keys_.enter();
	keys_.set_focus(2, 0, true);
}

void DownloadsSection::run(const dl::Action &action, const dl::Item &item, hui::ui::Feedback &fb) {
	if (!gate_.may_open() && action.kind != dl::ActionKind::DeleteFiles) {
		context_.toasts.push("Wait a moment: the service is still checking what would be deleted.", ToastKind::Info, 4.0f);
		fb.play(Cue::error);
		return;   // a question, the password keyboard or the folder picker would be open when its answer comes
	}
	switch (action.kind) {
	case dl::ActionKind::Install:
		context_.navigation.open_install(item.id);
		fb.play(Cue::select);
		return;
	case dl::ActionKind::Password:
		open_password(item);
		fb.play(Cue::modal_open);
		return;
	case dl::ActionKind::Move:
		if (item.nospace)
			choose_drive(item, fb);
		else
			choose_folder(item);
		return;
	case dl::ActionKind::Cancel:
	case dl::ActionKind::Stop:
	case dl::ActionKind::Answer:
		confirm_open_ = true;
		confirm_key_ = item.key;
		confirm_action_ = action;
		confirm_focus_.opened();
		fb.play(Cue::modal_open);
		return;
	case dl::ActionKind::DeleteFiles:
		// the service deletes the job's files through its safe remover: it says what that takes, then the question is asked
		menu_open_ = false;
		ask_delete(item, fb);
		return;
	case dl::ActionKind::Remove:
		if (kConfirmRemove) {
			dl::Action ask = action;
			ask.confirm = true;
			ask.heading = "Remove it from the list?";
			ask.body = "Saved files stay on the console.";
			ask.yes = "Remove";
			ask.no = "Keep it";
			confirm_open_ = true;
			confirm_key_ = item.key;
			confirm_action_ = ask;
			confirm_focus_.opened();
			fb.play(Cue::modal_open);
			return;
		}
		break;
	default: break;
	}
	send(dl::request_for(item, action.kind));
	fb.play(Cue::select);
}

void DownloadsSection::choose_drive(const dl::Item &item, hui::ui::Feedback &fb) {
	menu_open_ = false;
	space_key_ = item.key;
	space_asking_ = true;
	const std::string folder = !item.folder.empty() ? item.folder : context_.source.snapshot()->status.value.str("default_folder");
	const std::string key = item.key;
	// what it takes is the service's own figure for the job (it counts the unpacking, the clusters and the files already in place)
	space_asked_ = context_.results.submit(api::space(folder, item.need, 0, 0, std::max(item.total, item.largest), true),
	                                       [this, key](const ActionResult &r) { drives_answered(key, r.id, r); });
	fb.play(Cue::select);
}

void DownloadsSection::drives_answered(const std::string &key, uint64_t asked, const ActionResult &result) {
	if (!space_asking_ || asked != space_asked_)
		return;   // closed with ○, or asked again
	space_asking_ = false;
	const dl::Item *it = find(key);
	if (!it)
		return;
	if (!result.reply.ok) {
		// the service could not say: the folder picker still lets the job go somewhere else
		context_.toasts.push(result.reply.error.empty() ? "Could not check the other drives." : result.reply.error, ToastKind::Warning, 5.0f);
		choose_folder(*it);
		return;
	}
	const SpaceAnswer answer = parse_space(result.reply.json);
	if (answer.known && answer.fits) {
		// room was made since it stopped: no need to move it
		send(dl::request_for(*it, dl::ActionKind::Resume));
		context_.toasts.push("There is room again. Trying " + it->name + " once more.", ToastKind::Info);
		return;
	}
	space_.open(make_offer(answer, it->folder), it->name);
	context_.navigation.want_focus = true;
}

// ---------- update ----------

void DownloadsSection::update(const SectionFrame &f) {
	const float dt = f.dt;
	const bool reduced = context_.reduced_motion;
	time_ += dt;
	connected_ = f.snapshot.connected();
	want_rail_ = false;

	if (context_.downloads.revision() != revision_ || context_.installs.revision() != installs_revision_)
		rebuild();
	else
		since_poll_ += dt;
	if (delete_cue_) {
		delete_cue_ = false;
		f.feedback.play(Cue::modal_open);
	}
	if (gate_.slow(dt))   // the service is still measuring what a deletion would take (a big folder on a USB drive takes a while)
		context_.toasts.push("Checking what would be deleted. A big folder takes a moment...", ToastKind::Info, 6.0f);

	// the focused card keeps its place when the list changes under it
	const int n = static_cast<int>(rows_.size());
	if (n > 0) {
		if (!focus_key_.empty())
			for (int i = 0; i < n; i++)
				if (rows_[static_cast<size_t>(i)].key == focus_key_) {
					cell_ = i;
					break;
				}
		cell_ = std::clamp(cell_, 0, n - 1);
		focus_key_ = rows_[static_cast<size_t>(cell_)].key;
	} else {
		cell_ = 0;
		focus_key_.clear();
	}

	// a download that has just failed for want of a password asks for it by itself, once (web promptFor). Ones that were
	// already waiting when the screen opened only show their button.
	{
		const auto key_of = [](const dl::Item &it) { return it.key + ":password:" + it.note; };
		if (!asked_ready_) {
			asked_.clear();
			for (const dl::Item &it : all_)
				if (it.failed && it.needpass)
					asked_.insert(key_of(it));
			asked_ready_ = true;
		} else {
			for (const dl::Item &it : all_) {
				if (!it.failed || !it.needpass || asked_.count(key_of(it)))
					continue;
				asked_.insert(key_of(it));
				if (f.focused && !dialog_open() && bar_ < 0 && !pass_open_)
					open_password(it);
			}
		}
	}

	// A restart of the service numbers its jobs from 1 again: a dialog about "job:3" would be about another job now, and a
	// "yes" would reach it. Every dialog that holds a job's key closes.
	if (context_.downloads.service_epoch() != service_epoch_) {
		service_epoch_ = context_.downloads.service_epoch();
		menu_open_ = confirm_open_ = false;
		space_.close();
		space_asking_ = false;
		if (pass_open_)
			close_password();
	}
	// the dialogs follow their item; one that disappeared closes
	if (menu_open_ && !find(menu_key_))
		menu_open_ = false;
	if (confirm_open_ && !find(confirm_key_))
		confirm_open_ = false;
	if (pass_open_ && !find(pass_key_))
		close_password();
	if (space_.is_open() && !find(space_key_))
		space_.close();

	// debrid-manager: Task 8. The folder picker takes the pad while it is open; what it chose is sent as the web page's moveJob does
	picker_.update(f);
	{
		std::string chosen;
		if (picker_.take_chosen(chosen) && !chosen.empty()) {
			if (const dl::Item *it = find(move_key_)) {
				send(dl::request_for(*it, dl::ActionKind::Move, chosen));
				settings_.set_folder(chosen);
				context_.toasts.push("Moving to " + chosen, ToastKind::Info);
			}
			move_key_.clear();
		}
		const std::string err = settings_.take_error();
		if (!err.empty())
			context_.toasts.push(err, ToastKind::Error, 6.0f);
	}
	// debrid-manager: smart space. The drive of the question was chosen: the job moves there (the service checks again and says no
	// if the room has gone); "Choose a folder..." is the picker, as Move always was
	const bool space_had_pad = space_.is_open();
	space_.update(f);
	{
		const SpaceDialog::Answer answer = space_.take_answer();
		const dl::Item *it = find(space_key_);
		if (answer.kind == SpaceDialog::Answer::Kind::Drive && it && answer.index < space_.offer().choices.size()) {
			const SpaceChoice &choice = space_.offer().choices[answer.index];
			send(dl::request_for(*it, dl::ActionKind::Move, choice.folder));
			context_.toasts.push("Moving to " + choice.label, ToastKind::Info);
		} else if (answer.kind == SpaceDialog::Answer::Kind::Folder && it) {
			choose_folder(*it);
		}
	}
	space_line_ = downloads_space_line(f.snapshot.space.value);
	if (f.focused && !picker_.is_open() && !space_had_pad && !space_.is_open()) {
		if (confirm_open_)
			input_confirm(f);
		else if (menu_open_)
			input_menu(f);
		else if (pass_open_)
			input_password(f);
		else
			input_list(f);
	}
	if (rows_.empty())
		cell_ = 0;
	else {
		cell_ = std::clamp(cell_, 0, static_cast<int>(rows_.size()) - 1);
		focus_key_ = rows_[static_cast<size_t>(cell_)].key;
	}

	// ---- motion ----
	// debrid-manager: Polish P2. Panels open on the theme's spring and close faster (Reduce motion: a plain fade), core/motion.hpp
	const auto approach = [&](Presence &value, bool open) { value.step(open, dt, reduced); };
	approach(menu_amount_, menu_open_);
	approach(confirm_amount_, confirm_open_);
	approach(pass_amount_, pass_open_);
	if (pass_open_ || pass_amount_ > 0.02f) {
		keys_.style.reduced_motion = reduced;
		keys_.set_length(character_count(pass_text_));
		keys_.set_active(pass_zone_ == 0);
		keys_.update(dt);
	}
	if (menu_open_)
		menu_pill_.target(menu_row(static_cast<size_t>(menu_focus_), menu_actions_.size()));
	menu_pill_.update(dt);
	if (reduced)
		menu_pill_.snap(menu_row(static_cast<size_t>(std::min<int>(menu_focus_, static_cast<int>(menu_actions_.size()) - 1)), menu_actions_.size()));

	if (depth_.count() != n)
		depth_.resize(n);
	depth_.focus(f.focused && bar_ < 0 && !dialog_open() ? cell_ : -1);
	depth_.update(dt, reduced);
	bar_depth_.focus(f.focused && bar_ >= 0 && !dialog_open() ? bar_ : -1);
	bar_depth_.update(dt, reduced);

	const Rect area = list_area();
	if (n > 0) {
		const float content = tops_.back() + item_height(rows_.back()) + 12.0f;  // room for the focus ring under the last card
		const size_t c = static_cast<size_t>(cell_);
		scroll_.reveal(tops_[c], tops_[c] + item_height(rows_[c]), area.h, kFadeH + 8.0f, content);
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

	// each card's filament: the fraction eases toward the service's number, the shimmer travels at a speed tied to
	// the rate, a finished one settles
	std::set<std::string> live;
	for (const dl::Item &it : rows_) {
		live.insert(it.key);
		auto found = fx_.find(it.key);
		const bool fresh = found == fx_.end();
		CardFx &fx = fx_[it.key];
		const float target = static_cast<float>(it.fraction());
		if (fresh || reduced || target < fx.shown - 0.02f)
			fx.shown = target;
		else
			fx.shown = ease_toward(fx.shown, target, dt, 0.30f);
		if (!reduced && it.look == dl::Look::Active)
			fx.phase = std::fmod(fx.phase + dl::shimmer_speed(it.speed) * dt, 240.0f * 1000.0f);
		if (it.look == dl::Look::Done)
			fx.settle = (fresh || reduced) ? 1.0f : std::min(1.0f, fx.settle + dt / 0.9f);
		else
			fx.settle = 0.0f;
	}
	for (auto it = fx_.begin(); it != fx_.end();) {
		if (live.count(it->first))
			++it;
		else
			it = fx_.erase(it);
	}

	// the sparkline's scale follows the focused transfer's peak, calmly
	if (const dl::Item *fi = focused_item()) {
		const double target = dl::chart_ceiling(context_.downloads.history().peak(fi->key) * 1.08);
		if (ceiling_key_ != fi->key || reduced) {
			ceiling_key_ = fi->key;
			ceiling_ = target;
		} else {
			ceiling_ += (target - ceiling_) * (1.0 - std::exp(-static_cast<double>(dt) / 0.4));
		}
	}

	// where the amber light goes
	focus_rect_ = {};
	if (f.focused) {
		if (bar_ >= 0) {
			const Header h = header();
			focus_rect_ = bar_ == 2 ? h.pill : h.chip[bar_];
		} else if (n > 0) {
			const Rect c = card_rect(static_cast<size_t>(cell_));
			const float y0 = std::max(c.y, kArea.y), y1 = std::min(c.y + c.h, kArea.y + kArea.h);
			focus_rect_ = {c.x, y0, c.w, std::max(y1 - y0, 0.0f)};
		}
	}
	(void)area;
	build_hints();
}

void DownloadsSection::build_hints() {
	hints_.clear();
	if (picker_.is_open()) {
		for (const Hint &h : picker_.hints())
			hints_.push_back(h);
		return;
	}
	if (space_.is_open()) {
		for (const Hint &h : space_.hints())
			hints_.push_back(h);
		return;
	}
	if (confirm_open_) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (menu_open_) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (pass_open_) {
		if (pass_zone_ == 0) {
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
	if (bar_ >= 0) {
		hints_.push_back({Button::cross, bar_ == 2 ? "Clear finished" : bar_ == 0 ? (filter_ == dl::Filter::Active ? "Show all" : "Show active")
		                                                                          : (filter_ == dl::Filter::Attention ? "Show all" : "Show problems")});
		return;
	}
	if (const dl::Item *it = focused_item()) {
		const std::vector<dl::Action> actions = dl::actions_for(*it, kFolderPicker, installable(*it));
		if (const dl::Action *primary = dl::primary_action(actions)) {
			// a stable string for each label: Hint holds a pointer
			const char *label = "Select";
			switch (primary->kind) {
			case dl::ActionKind::Install: label = "Install"; break;
			case dl::ActionKind::Password: label = "Enter password"; break;
			case dl::ActionKind::Resume: label = it->failed ? "Retry" : "Resume"; break;
			case dl::ActionKind::Pause: label = "Pause"; break;
			case dl::ActionKind::Remove: label = "Remove from list"; break;
			case dl::ActionKind::Stop: label = "Stop"; break;
			case dl::ActionKind::Answer: label = "Answer"; break;
			case dl::ActionKind::Move: label = "Choose another drive"; break;   // only a job stopped for space has Move as its main action
			default: break;
			}
			hints_.push_back({Button::cross, label});
		}
		if (!actions.empty())
			hints_.push_back({Button::square, "More"});
	}
	if (counts_.finished > 0)
		hints_.push_back({Button::triangle, "Clear finished"});
}

// ---------- the pad ----------

void DownloadsSection::input_list(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	const int n = static_cast<int>(rows_.size());

	if (bar_ >= 0) {
		const int before = bar_;
		switch (pad.nav) {
		case Direction::left:
			if (bar_ == 0)
				want_rail_ = true;
			else
				bar_--;
			break;
		case Direction::right:
			if (bar_ < (counts_.finished > 0 ? 2 : 1))
				bar_++;
			break;
		case Direction::down:
			if (n > 0)
				bar_ = -1;
			break;
		default: break;
		}
		if (bar_ >= 0 && bar_ == 2 && counts_.finished == 0)
			bar_ = 1;
		if (bar_ != before)
			f.feedback.play(Cue::focus);
		if (bar_ >= 0)
			bar_last_ = bar_;
		if (bar_ >= 0 && pad.is_pressed(Action::confirm)) {
			if (bar_ == 2) {
				send(dl::clear_request());
				f.feedback.play(Cue::select);
			} else {
				const dl::Filter chosen = bar_ == 0 ? dl::Filter::Active : dl::Filter::Attention;
				filter_ = filter_ == chosen ? dl::Filter::All : chosen;
				apply_filter();
				cell_ = 0;
				focus_key_.clear();
				scroll_.position.snap(0.0f);
				f.feedback.play(Cue::tab);
			}
		}
		return;
	}

	int next = cell_;
	switch (pad.nav) {
	case Direction::left: want_rail_ = true; break;
	case Direction::down:
		if (cell_ + 1 < n)
			next = cell_ + 1;
		break;
	case Direction::up:
		if (cell_ > 0)
			next = cell_ - 1;
		else {
			bar_ = std::min(bar_last_, counts_.finished > 0 ? 2 : 1);
			f.feedback.play(Cue::focus);
		}
		break;
	default: break;
	}
	if (next != cell_) {
		cell_ = next;
		f.feedback.play(Cue::focus);
	}
	if (const dl::Item *it = focused_item()) {
		if (pad.is_pressed(Action::confirm)) {
			const std::vector<dl::Action> actions = dl::actions_for(*it, kFolderPicker, installable(*it));
			if (const dl::Action *primary = dl::primary_action(actions))
				run(*primary, *it, f.feedback);
		} else if (pad.is_pressed(Action::west)) {
			open_menu(*it, f.feedback);
		}
	}
	if (pad.is_pressed(Action::north) && counts_.finished > 0)
		clear_finished(f.feedback);
}

// Clear finished: from △ in the list and from the rail. True when it asked first (a confirmation is open and takes the pad).
bool DownloadsSection::clear_finished(hui::ui::Feedback &fb) {
	if (!gate_.may_open()) {
		context_.toasts.push("Wait a moment: the service is still checking what would be deleted.", ToastKind::Info, 4.0f);
		fb.play(Cue::error);
		return false;
	}
	if (kConfirmClear) {
		dl::Action ask;
		ask.kind = dl::ActionKind::Remove;
		ask.confirm = true;
		ask.heading = "Clear finished downloads?";
		ask.body = "Finished downloads leave the list. Their files stay on the console.";
		ask.yes = "Clear";
		ask.no = "Keep them";
		confirm_open_ = true;
		confirm_key_.clear();
		confirm_action_ = ask;
		confirm_focus_.opened();
		fb.play(Cue::modal_open);
		return true;
	}
	send(dl::clear_request());
	fb.play(Cue::select);
	return false;
}

void DownloadsSection::input_menu(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	const int n = static_cast<int>(menu_actions_.size());
	if (pad.nav == Direction::down && menu_focus_ + 1 < n) {
		menu_focus_++;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::up && menu_focus_ > 0) {
		menu_focus_--;
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm) && menu_focus_ < n) {
		const dl::Item *it = find(menu_key_);
		const dl::Action action = menu_actions_[static_cast<size_t>(menu_focus_)];
		menu_open_ = false;
		if (it)
			run(action, *it, f.feedback);
	}
}

void DownloadsSection::input_confirm(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	if (pad.nav == Direction::left && confirm_focus_.index() > 0) {
		confirm_focus_.move_to(0);
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::right && confirm_focus_.index() < 1) {
		confirm_focus_.move_to(1);
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm)) {
		if (confirm_focus_.on_yes()) {
			if (confirm_key_.empty()) {
				send(dl::clear_request());
			} else if (const dl::Item *it = find(confirm_key_)) {
				if (confirm_action_.kind == dl::ActionKind::DeleteFiles)
					send_delete(*it);
				else
					send(dl::request_for(*it, confirm_action_.kind, confirm_action_.kind == dl::ActionKind::Answer ? "1" : ""));
			}
			f.feedback.play(Cue::select);
		} else {
			if (const dl::Item *it = confirm_action_.kind == dl::ActionKind::Answer ? find(confirm_key_) : nullptr)
				send(dl::request_for(*it, confirm_action_.kind, "0"));   // no is an answer too; circle leaves the question open
			f.feedback.play(Cue::back);
		}
		confirm_open_ = false;
	}
}

void DownloadsSection::input_password(const SectionFrame &f) {
	const hui::InputFrame &pad = f.pad;
	using hui::Action;
	using hui::Direction;
	if (pass_zone_ == 0) {
		const hui::ui::Event ev = keys_.handle(pad, f.feedback);
		if (ev == hui::ui::Event::activated) {
			// Done: send it (an empty one is not sent, as on the web page)
			if (!pass_text_.empty()) {
				if (const dl::Item *it = find(pass_key_))
					send(dl::request_for(*it, dl::ActionKind::Password, pass_text_));
				close_password();
			}
		} else if (ev != hui::ui::Event::moved && pad.nav == Direction::up && keys_.focus_row() == 0) {
			pass_zone_ = 1;
			f.feedback.play(Cue::focus);
		}
		return;
	}
	if (pad.nav == Direction::left && pass_chip_ > 0) {
		pass_chip_--;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::right && pass_chip_ < 1) {
		pass_chip_++;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::down) {
		pass_zone_ = 0;
		f.feedback.play(Cue::focus);
	}
	if (pad.is_pressed(Action::confirm)) {
		if (pass_chip_ == 0) {
			pass_show_ = !pass_show_;
			toggle_cue(f.feedback, pass_show_);
		} else {
			close_password();
			f.feedback.play(Cue::back);
		}
	}
}

// ---------- drawing ----------

float DownloadsSection::draw_chip(DrawList &list, float x, float cy, const std::string &text, Color fg) const {
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float w = font.measure(text, 24.0f) + 30.0f;
	chip_fill(list, {x, cy - 18.0f, w, 36.0f}, 18.0f, fg);
	hui::ui::text(list, font, text, x + w / 2.0f, baseline(cy, 24.0f), 24.0f, fg, Align::center);
	return w;
}

Color DownloadsSection::state_color(const dl::Item &it) const {
	const Tokens &k = tokens();
	if (it.tone == Tone::Good)
		return k.success;
	if (it.tone == Tone::Bad)
		return k.danger;
	return it.look == dl::Look::Active || it.look == dl::Look::Indeterminate ? k.accent : k.muted;
}

void DownloadsSection::draw_pill(const SectionDraw &d, const Rect &r, Button glyph, const std::string &text, float alpha) const {
	const Tokens &k = tokens();
	const float cy = r.cy();
	d.list.push_opacity(alpha);
	d.list.bordered_rect(r, 26.0f, k.raised.with_alpha(0.9f), 1.5f, k.line);
	hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
	hui::ui::draw_button(d.list, context_.fonts, style, glyph, r.x + 18.0f, cy, 34.0f);
	hui::ui::text(d.list, context_.fonts.semibold, text, r.x + 18.0f + hui::ui::button_width(glyph, 34.0f) + 12.0f, baseline(cy, 24.0f), 24.0f, k.text);
	d.list.pop_opacity();
}

void DownloadsSection::draw_header(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const Header h = header();
	const float cy = kArea.y + 34.0f;

	// the status line: how many are going, waiting, in trouble, and the combined speed
	std::string status;
	const auto add = [&](const std::string &part) {
		if (!status.empty())
			status += kDot;
		status += part;
	};
	if (counts_.running > 0)
		add(std::to_string(counts_.running) + " active");
	if (counts_.queued > 0)
		add(std::to_string(counts_.queued) + " queued");
	if (counts_.attention > 0)
		add(std::to_string(counts_.attention) + (counts_.attention == 1 ? " needs attention" : " need attention"));
	if (status.empty())
		status = counts_.total > 0 ? "Nothing is downloading" : "No downloads yet";
	const float room = h.status_right - kArea.x - 24.0f;
	const std::string speed = counts_.speed > 0 ? format_speed(counts_.speed) : std::string();
	const float speed_w = speed.empty() ? 0.0f : context_.fonts.semibold.measure(speed, 28.0f) + 30.0f;
	// debrid-manager: smart space. The drive's room, in one line under the status: what is free now, and what will be once the queue
	// is done (the number the header of the title shows)
	const float status_y = space_line_.empty() ? kArea.y + 41.0f : kArea.y + 34.0f;
	const float used = hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, status, 28.0f, room - speed_w), kArea.x, status_y, 28.0f,
	                                 counts_.attention > 0 && counts_.running == 0 && counts_.queued == 0 ? k.danger : k.muted);
	if (!speed.empty())
		hui::ui::text(d.list, context_.fonts.semibold, speed, kArea.x + used + 30.0f, status_y, 28.0f, k.accent);
	if (!space_line_.empty())
		hui::ui::text(d.list, context_.fonts.regular, fitted(context_.fonts.regular, space_line_, 22.0f, room), kArea.x, kArea.y + 68.0f, 22.0f, k.muted.with_alpha(0.85f));

	// the filters
	const char *labels[2] = {"Active", "Needs attention"};
	Painter paint(d.list, context_.fonts, context_.theme);
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < 2; i++) {
			if ((i == bar_depth_.focused()) != (pass == 1))
				continue;
			const bool on = filter_ == (i == 0 ? dl::Filter::Active : dl::Filter::Attention);
			DepthScope scope(d.list, h.chip[i], bar_depth_, i);
			if (on)
				d.list.rounded_rect(h.chip[i], 22.0f, scope.tint(k.accent));
			else
				d.list.bordered_rect(h.chip[i], 22.0f, scope.tint(k.raised.with_alpha(0.9f)), 1.5f, scope.tint(k.line));
			const float amount = bar_depth_.focused() == i ? std::clamp((bar_depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
			paint.focus_ring(h.chip[i], 22.0f, amount);
			hui::ui::text(d.list, context_.fonts.semibold, labels[i], h.chip[i].cx(), baseline(cy, 24.0f), 24.0f, scope.tint(on ? k.accent_text : k.text), Align::center);
		}
	}
	// Clear finished
	{
		DepthScope scope(d.list, h.pill, bar_depth_, 2);
		draw_pill(d, h.pill, Button::triangle, "Clear finished", counts_.finished > 0 ? 1.0f : 0.45f);
		const float amount = bar_depth_.focused() == 2 ? std::clamp((bar_depth_.scale(2) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
		paint.focus_ring(h.pill, 26.0f, amount);
	}
}

void DownloadsSection::draw_card(const SectionDraw &d, size_t index, const Rect &c) const {
	const Tokens &k = tokens();
	const dl::Item &it = rows_[index];
	const int i = static_cast<int>(index);
	const float focus = depth_.focused() == i ? std::clamp((depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
	DepthScope scope(d.list, c, depth_, i);
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(c);
	if (scope.dim() > 0.0f)
		d.list.rounded_rect(c, context_.theme.radius_card, Color{0.0f, 0.0f, 0.0f, scope.dim()});
	light_surface(d.list, d.light, c, context_.theme.radius_card);
	paint.focus_ring(c, context_.theme.radius_card, focus);

	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const Color state = state_color(it);

	// row A: the kind, the name, the state
	const Rect box{c.x + 20.0f, c.y + 12.0f, 48.0f, 48.0f};
	d.list.rounded_rect(box, 14.0f, scope.tint(mix(k.raised, k.accent, 0.10f * focus)));
	draw_kind_glyph(d.list, it, box.cx(), box.cy(), scope.tint(mix(k.muted, k.accent, 0.35f + 0.65f * focus)));
	const float chip_w = semibold.measure(it.label, 24.0f) + 30.0f;
	const float chip_x = c.x + c.w - 22.0f - chip_w;
	draw_chip(d.list, chip_x, c.y + 34.0f, it.label, scope.tint(state));
	const float tx = c.x + 84.0f, tw = chip_x - 16.0f - tx;
	const float ty = c.y + 44.0f;
	const float full = semibold.measure(it.name, 28.0f);
	if (full > tw && focus > 0.9f && !context_.reduced_motion && focus_age_ > 0.8f) {
		const float over = full - tw, speed = 90.0f;
		const float cycle = over / speed + 1.6f;
		const float t = std::fmod(focus_age_ - 0.8f, cycle + 0.8f);
		const float offset = std::min(t * speed, over);
		d.list.push_clip({tx, c.y + 10.0f, tw, 42.0f});
		hui::ui::text(d.list, semibold, it.name, tx - offset, ty, 28.0f, scope.tint(k.text));
		d.list.pop_clip();
	} else {
		hui::ui::text(d.list, semibold, fitted(semibold, it.name, 28.0f, tw), tx, ty, 28.0f, scope.tint(k.text));
	}

	// row B: the filament
	const auto found = fx_.find(it.key);
	CardFx fx;
	if (found != fx_.end())
		fx = found->second;
	FilamentSpec spec;
	spec.look = it.look;
	spec.fraction = fx.shown;
	spec.phase = fx.phase;
	spec.rate = it.look == dl::Look::Active ? dl::rate_class(it.speed) : 0.0f;
	spec.settle = fx.settle;
	spec.time = d.time;
	spec.reduced = context_.reduced_motion;
	spec.dim = scope.dim();
	draw_filament_bar(d.list, c.x + 24.0f, c.y + 72.0f, c.w - 48.0f, spec);

	// row C: how much, and the pace (or where it is from)
	const float cw = c.w - 48.0f;
	const std::string right = it.pace.empty() ? it.source : it.pace;
	const float right_w = std::min(cw * 0.55f, semibold.measure(right, 24.0f));
	hui::ui::text(d.list, regular, fitted(regular, it.metrics, 24.0f, cw - right_w - 20.0f), c.x + 24.0f, c.y + 112.0f, 24.0f, scope.tint(k.muted));
	hui::ui::text(d.list, semibold, fitted(semibold, right, 24.0f, right_w), c.x + c.w - 24.0f, c.y + 112.0f, 24.0f,
	              scope.tint(it.pace.empty() ? k.muted : (it.look == dl::Look::Active ? k.accent : k.muted)), Align::right);

	// row D: the error or the note
	if (!it.note.empty())
		hui::ui::text(d.list, regular, fitted(regular, it.note, 24.0f, cw), c.x + 24.0f, c.y + kCardH + 22.0f, 24.0f,
		              scope.tint(it.tone == Tone::Bad ? k.danger : k.muted));
}

void DownloadsSection::draw_cards(const SectionDraw &d) const {
	const Rect area = list_area();
	const float bottom = area.y + area.h;
	const int focused = depth_.focused();
	const float x0 = area.x - 24.0f, w = area.w + 48.0f;
	const float scroll = scroll_.offset();

	auto cards = [&](float y0, float y1) {
		d.list.push_clip({x0, y0, w, y1 - y0});
		for (int pass = 0; pass < 2; pass++) {
			for (size_t i = 0; i < rows_.size(); i++) {
				if ((static_cast<int>(i) == focused) != (pass == 1))
					continue;
				const Rect c = card_rect(i);
				if (c.y + c.h < y0 - 24.0f || c.y > y1 + 24.0f)
					continue;
				draw_card(d, i, c);
			}
		}
		d.list.pop_clip();
	};

	// debrid-manager: Polish P4. A card cut by the edge of the area dissolves over kFadeH: the cards are drawn once and the shell lays
	// the background back over the cut edge (EdgeFade)
	const float content_bottom = area.y + tops_.back() + item_height(rows_.back()) - scroll;
	const bool fade_top = scroll > 0.5f;
	const bool fade_bottom = content_bottom > bottom + 0.5f;
	cards(fade_top ? area.y : area.y - 12.0f, fade_bottom ? bottom : bottom + 6.0f);
	d.fade = EdgeFade{{x0, area.y, w, bottom - area.y}, kFadeH, fade_top, fade_bottom};
}

void DownloadsSection::draw_panel(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const dl::Item *item = focused_item();
	if (!item)
		return;
	const Rect P = panel_rect();
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(P);
	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;
	const float x = P.x + 28.0f, w = P.w - 56.0f;
	const SpeedHistory &history = context_.downloads.history();

	// the name, two lines at most, and what it is
	const std::vector<std::string> lines = wrap_name(semibold, item->name, 28.0f, w, 2);
	for (size_t i = 0; i < lines.size(); i++)
		hui::ui::text(d.list, semibold, lines[i], x, P.y + 50.0f + static_cast<float>(i) * 36.0f, 28.0f, k.text);
	{
		const float cy = P.y + 128.0f;
		float cx = x;
		cx += draw_chip(d.list, cx, cy, item->source, k.muted) + 10.0f;
		draw_chip(d.list, cx, cy, item->label, state_color(*item));
	}

	// does it have a speed to show? Then speed, time left and the 60 s sparkline; otherwise what it is doing instead
	const std::vector<SparkPoint> points = history.series(item->key);
	const double peak = history.peak(item->key);
	const bool transferring = item->running || peak > 0.0;
	bool note_shown = false;
	if (transferring) {
		// speed and time left, big enough for the couch
		const float colw = w / 2.0f;
		hui::ui::text(d.list, regular, "Speed", x, P.y + 190.0f, 24.0f, k.muted);
		hui::ui::text(d.list, regular, "Time left", x + colw, P.y + 190.0f, 24.0f, k.muted);
		const bool going = item->running && item->speed > 0;
		hui::ui::text(d.list, context_.fonts.display, going ? format_speed(item->speed) : std::string("-"), x, P.y + 242.0f, 46.0f, going ? k.accent : k.muted);
		const std::string left = item->eta >= 0 ? format_eta(item->eta) : std::string();
		hui::ui::text(d.list, context_.fonts.display, left.empty() ? std::string("-") : left, x + colw, P.y + 242.0f, 46.0f, left.empty() ? k.muted : k.text);

		// the 60 s sparkline
		hui::ui::text(d.list, regular, "Last 60 seconds", x, P.y + 308.0f, 24.0f, k.muted);
		if (peak > 0.0)
			hui::ui::text(d.list, semibold, "Peak " + format_speed(static_cast<int64_t>(peak)), x + w, P.y + 308.0f, 24.0f, k.text, Align::right);
		const Rect plot{x, P.y + 326.0f, w, 168.0f};
		SparkSpec spark;
		spark.area = plot;
		spark.ceiling = ceiling_;
		spark.scroll_s = context_.reduced_motion ? 0.0f : std::min(since_poll_, 1.0f);
		const bool flat = peak <= 0.0;
		draw_sparkline(d.list, flat ? std::vector<SparkPoint>() : points, spark);
		if (flat)
			hui::ui::text(d.list, regular, "Measuring the speed...", plot.cx(), plot.y + plot.h * 0.75f + 8.0f, 24.0f, k.muted, Align::center); // between the grid lines
		hui::ui::text(d.list, regular, "60 s ago", x, P.y + 526.0f, 24.0f, k.muted);
		hui::ui::text(d.list, regular, "now", x + w, P.y + 526.0f, 24.0f, k.muted, Align::right);
	} else {
		// not transferring: where it stands, why, and what to do about it (no empty chart)
		const dl::Explanation about = dl::explain(*item);
		const float colw = w / 2.0f;
		hui::ui::text(d.list, regular, "Done", x, P.y + 190.0f, 24.0f, k.muted);
		hui::ui::text(d.list, regular, "Size", x + colw, P.y + 190.0f, 24.0f, k.muted);
		const bool known = item->has_total();
		hui::ui::text(d.list, context_.fonts.display, known ? std::to_string(static_cast<int>(std::floor(item->percent))) + "%" : std::string("-"), x, P.y + 242.0f, 46.0f, known ? k.text : k.muted);
		hui::ui::text(d.list, context_.fonts.display, known ? format_bytes(item->total) : std::string("-"), x + colw, P.y + 242.0f, 46.0f, known ? k.text : k.muted);

		float y = P.y + 322.0f;
		hui::ui::text(d.list, semibold, fitted(semibold, about.heading, 30.0f, w), x, y, 30.0f, state_color(*item));
		y += 40.0f;
		const auto lines = [&](const std::string &text, Color color) {
			if (text.empty())
				return;
			for (const std::string &part : wrap_name(regular, text, 24.0f, w, 3)) {
				hui::ui::text(d.list, regular, part, x, y, 24.0f, color);
				y += 32.0f;
			}
			y += 6.0f;
		};
		lines(about.summary, k.text);
		lines(about.detail, item->tone == Tone::Bad ? k.danger : k.muted);
		lines(about.hint, k.muted);
		note_shown = true;
		// the main button, as the card's cross button does it
		const std::vector<dl::Action> actions = dl::actions_for(*item, kFolderPicker, installable(*item));
		if (const dl::Action *primary = dl::primary_action(actions)) {
			const float pw = 18.0f + hui::ui::button_width(Button::cross, 34.0f) + 12.0f + semibold.measure(primary->label, 24.0f) + 26.0f;
			draw_pill(d, Rect{x, std::min(y - 10.0f, P.y + 480.0f), std::min(pw, w), 52.0f}, Button::cross, primary->label, 1.0f);
		}
	}

	// where it goes, how it is connected, and the note
	float y = P.y + 574.0f;
	if (!item->path.empty()) {
		hui::ui::text(d.list, regular, fitted(regular, "Saved to " + item->path, 24.0f, w), x, y, 24.0f, k.muted);
		y += 34.0f;
	}
	if (!item->details.empty()) {
		hui::ui::text(d.list, regular, fitted(regular, item->details, 24.0f, w), x, y, 24.0f, k.muted);
		y += 34.0f;
	}
	if (!item->note.empty() && !note_shown) {
		const std::vector<std::string> note = wrap_name(regular, item->note, 24.0f, w, 2);
		for (const std::string &part : note) {
			if (y > P.y + P.h - 14.0f)
				break;
			hui::ui::text(d.list, regular, part, x, y, 24.0f, item->tone == Tone::Bad ? k.danger : k.muted);
			y += 32.0f;
		}
	}
}

void DownloadsSection::draw_empty(const SectionDraw &d, const Snapshot &snapshot) const {
	const Tokens &k = tokens();
	std::string head, body;
	if (!snapshot.jobs.has()) {
		head = snapshot.jobs.error.empty() ? "Loading your downloads..." : "Could not load your downloads";
		body = snapshot.jobs.error.empty() ? "One moment." : snapshot.jobs.error;
	} else if (counts_.total == 0) {
		head = "No downloads yet";
		body = "Pick something from a provider and it shows up here with its speed and progress.";
	} else {
		head = filter_ == dl::Filter::Attention ? "Nothing needs attention" : "Nothing is active";
		body = "Turn the filter off to see every download.";
	}
	const Rect area = list_area();
	const Rect card{area.x + (area.w + kPanelGap + 544.0f - 780.0f) / 2.0f, area.y + 120.0f, 780.0f, 300.0f};
	Painter paint(d.list, context_.fonts, context_.theme);
	paint.panel(card);
	d.list.circle(card.cx(), card.y + 84.0f, 48.0f, k.accent.with_alpha(0.12f));
	d.list.ring(card.cx(), card.y + 84.0f, 48.0f, 2.0f, k.accent.with_alpha(0.45f));
	draw_section_icon(d.list, context_.fonts, SectionId::Downloads, card.cx(), card.y + 84.0f, 48.0f, k.accent);
	hui::ui::text(d.list, context_.fonts.display, head, card.cx(), card.y + 190.0f, 40.0f, k.text, Align::center);
	hui::ui::paragraph(d.list, context_.fonts.regular, body, card.cx(), card.y + 236.0f, 26.0f, card.w - 120.0f, 36.0f, k.muted, 2, Align::center);
}

void DownloadsSection::draw_menu(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(menu_amount_);
	if (menu_actions_.empty())
		return;
	DrawList &list = d.overlay;
	const size_t n = menu_actions_.size();
	const Rect r = menu_panel(n);
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, r);
	util::panel_content(list, a);
	const Rect p = menu_pill_.value();
	list.shadow({p.x, p.y + 4.0f, p.w, p.h}, 16.0f, 16.0f, k.accent.with_alpha(0.25f));
	list.rounded_rect(p, 16.0f, k.accent);
	for (size_t i = 0; i < n; i++) {
		const Rect row = menu_row(i, n);
		const float under = smooth01(1.0f - std::fabs(p.cy() - row.cy()) / 60.0f);
		const Color base = menu_actions_[i].danger ? k.danger : k.text;
		const Color ink = mix(base, k.accent_text, under);
		hui::ui::text(list, context_.fonts.semibold, menu_actions_[i].label, row.x + 24.0f, baseline(row.cy(), 28.0f), 28.0f, ink);
	}
	list.pop_transform();
	list.pop_opacity();
}

void DownloadsSection::draw_confirm(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(confirm_amount_);
	DrawList &list = d.overlay;
	list.rounded_rect({0.0f, 0.0f, kScreenW, kScreenH}, 0.0f, Color{0.02f, 0.025f, 0.03f, 0.62f * backing_alpha(a)});
	const dl::Item *item = confirm_action_.kind == dl::ActionKind::DeleteFiles ? nullptr : find(confirm_key_);   // the question of a delete names it itself
	const float w = 900.0f, inner = w - 80.0f;
	const std::vector<std::string> name_lines = item ? wrap_name(context_.fonts.semibold, item->name, 28.0f, inner, 2) : std::vector<std::string>();
	const std::vector<std::string> body_lines = context_.fonts.regular.font->wrap(confirm_action_.body, 26.0f, inner);
	const float h = 122.0f + 36.0f * static_cast<float>(name_lines.size()) + 8.0f + 36.0f * static_cast<float>(body_lines.size()) + 22.0f + 64.0f + 40.0f - 6.0f;
	const Rect r{(kScreenW - w) / 2.0f, (kScreenH - h) / 2.0f - 20.0f, w, h};
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, r);
	util::panel_content(list, a);   // the backing leads, the content follows
	const float x = r.x + 40.0f;
	hui::ui::text(list, context_.fonts.display, confirm_action_.heading, x, r.y + 70.0f, 36.0f, k.text);
	float y = r.y + 122.0f;
	for (const std::string &part : name_lines) {
		hui::ui::text(list, context_.fonts.semibold, part, x, y, 28.0f, k.text);
		y += 36.0f;
	}
	y += 8.0f;
	for (const std::string &part : body_lines) {
		hui::ui::text(list, context_.fonts.regular, part, x, y, 26.0f, k.muted);
		y += 36.0f;
	}
	const float by = r.y + r.h - 40.0f - 64.0f;
	const float yw = std::max(220.0f, context_.fonts.semibold.measure(confirm_action_.yes, 26.0f) + 64.0f);
	const float nw = std::max(220.0f, context_.fonts.semibold.measure(confirm_action_.no, 26.0f) + 64.0f);
	// the destructive choice is outlined in danger and fills when chosen; the safe one is an ordinary button
	const Rect yes{x, by, yw, 64.0f};
	const bool yes_on = confirm_focus_.on_yes();
	if (confirm_action_.kind == dl::ActionKind::Answer) {
		lit_button(list, paint, yes, confirm_action_.yes, ButtonKind::primary, Look{yes_on ? 1.0f : 0.0f, 0.0f, false});
		lit_button(list, paint, {x + yw + 20.0f, by, nw, 64.0f}, confirm_action_.no, ButtonKind::secondary, Look{yes_on ? 0.0f : 1.0f, 0.0f, false});
		list.pop_transform();
		list.pop_opacity();
		return;
	}
	list.bordered_rect(yes, context_.glass_theme.radius, yes_on ? k.danger : k.danger.with_alpha(0.10f), 1.5f, k.danger.with_alpha(yes_on ? 1.0f : 0.6f));
	hui::ui::text(list, context_.fonts.semibold, confirm_action_.yes, yes.cx(), baseline(yes.cy(), 26.0f), 26.0f, yes_on ? k.accent_text : k.danger, Align::center);
	paint.focus_ring(yes, context_.glass_theme.radius, yes_on ? 1.0f : 0.0f);
	lit_button(list, paint, {x + yw + 20.0f, by, nw, 64.0f}, confirm_action_.no, ButtonKind::primary, Look{confirm_focus_.index() == 1 ? 1.0f : 0.0f, 0.0f, false});
	list.pop_transform();
	list.pop_opacity();
}

void DownloadsSection::draw_password(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(pass_amount_);
	DrawList &list = d.overlay;
	const Rect P = pass_panel();
	util::push_panel(list, P, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, P, 1.0f);
	util::panel_content(list, a);

	// what it is for: the name and what the service said
	hui::ui::text(list, context_.fonts.semibold, fitted(context_.fonts.semibold, "Password for " + pass_name_, 26.0f, P.w - 56.0f), P.x + 28.0f, P.y + 42.0f, 26.0f, k.text);
	hui::ui::text(list, context_.fonts.regular, fitted(context_.fonts.regular, pass_why_, 24.0f, P.w - 56.0f), P.x + 28.0f, P.y + 76.0f, 24.0f, k.muted);

	const Rect field{P.x + 28.0f, P.y + 96.0f, 700.0f, 60.0f};
	const bool caret = std::fmod(d.time, 1.0f) < 0.6f && pass_zone_ == 0;
	paint.field(field, pass_show_ ? pass_text_ : std::string(), false, Look{pass_zone_ == 0 ? 1.0f : 0.0f, 0.0f, false});
	if (!pass_show_) {
		// hidden: one dot for each character
		const int count = character_count(pass_text_);
		float dx = field.x + 28.0f;
		for (int i = 0; i < count && dx < field.x + field.w - 30.0f; i++) {
			list.circle(dx, field.cy(), 6.0f, k.text);
			dx += 18.0f;
		}
		if (caret)
			list.rounded_rect({dx - 6.0f, field.cy() - 14.0f, 2.5f, 28.0f}, 1.0f, k.accent);
		if (count == 0 && !caret)
			hui::ui::text(list, context_.fonts.regular, "Type the password", field.x + 22.0f, baseline(field.cy(), 26.0f), 26.0f, k.muted);
	} else if (pass_text_.empty()) {
		hui::ui::text(list, context_.fonts.regular, "Type the password", field.x + 22.0f, baseline(field.cy(), 26.0f), 26.0f, k.muted);
	}
	const char *labels[2] = {pass_show_ ? "Hide" : "Show", "Cancel"};
	float cx = field.x + field.w + 24.0f;
	for (int i = 0; i < 2; i++) {
		const float w = context_.fonts.semibold.measure(labels[i], 24.0f) + 48.0f;
		const Rect c{cx, field.cy() - 26.0f, w, 52.0f};
		const bool focus = pass_zone_ == 1 && pass_chip_ == i;
		list.bordered_rect(c, 26.0f, k.raised.with_alpha(0.8f), 1.5f, k.line);
		hui::ui::text(list, context_.fonts.semibold, labels[i], c.cx(), baseline(c.cy(), 24.0f), 24.0f, k.text, Align::center);
		paint.focus_ring(c, 26.0f, focus ? 1.0f : 0.0f);
		cx += w + 12.0f;
	}
	hui::ui::Canvas canvas{list, context_.fonts, d.glass_texture, d.time};
	keys_.draw(canvas);
	list.pop_transform();
	list.pop_opacity();
}

void DownloadsSection::draw(const SectionDraw &d) const {
	d.list.push_opacity(1.0f - kUnderFade * picker_.shown());   // debrid-manager: Task 8: the folder picker's glass lets the cards fade back
	draw_header(d);
	if (!rows_.empty()) {
		draw_cards(d);
		draw_panel(d);
	} else {
		draw_empty(d, d.snapshot);
	}
	d.list.pop_opacity();
	if (menu_amount_ > 0.005f)
		draw_menu(d);
	if (pass_amount_ > 0.005f)
		draw_password(d);
	if (confirm_amount_ > 0.005f)
		draw_confirm(d);
	space_.draw(d);    // debrid-manager: smart space: the question of which drive, under the folder picker it can open
	picker_.draw(d);   // debrid-manager: Task 8
}

std::unique_ptr<Section> make_downloads_section(SectionContext &context) {
	return std::make_unique<DownloadsSection>(context);
}

} // namespace dm::ui
