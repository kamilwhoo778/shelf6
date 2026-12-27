// Debrid Manager - the Settings screen. See settings_section.hpp for what it does; core/accounts.hpp, signin.hpp,
// download_settings.hpp, folder_browser.hpp, service_update.hpp, title_update.hpp, preferences.hpp and text_doc.hpp hold what
// it knows. This file builds the rows, draws them and takes the pad.
//
// Layout (the content area is 1368 x 790 at 456,142):
//   tabs    60 px: Accounts, Downloads, Display, Service and updates, About
//   rows    the rest, in a Scroller that dissolves at its edges: headers, info lines and 84-130 px cards
// Dialogs on the overlay: the sign-in card, the folder picker, the text viewer and a confirmation.
#include "settings_section.hpp"

#include "../core/accounts.hpp"
#include "../core/library.hpp"
#include "../core/client.hpp"
#include "../core/download_settings.hpp"
#include "../core/installs.hpp"
#include "../core/service_update.hpp"
#include "../core/signin.hpp"
#include "../core/text_doc.hpp"
#include "../core/version.hpp"
#include "depth.hpp"
#include "filament.hpp"
#include "folder_picker.hpp"
#include "icons.hpp"
#include "sounds.hpp"
#include "signin_card.hpp"
#include "text_viewer.hpp"
#include "theme.hpp"
#include "light_draw.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

extern "C" int sha256_buf(const void *, size_t, char [65]);

namespace dm::ui {

using hui::audio::Cue;
using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::mix;
using hui::gfx::Rect;
using hui::ui::Button;
using hui::ui::ButtonKind;
using hui::ui::Hint;
using hui::ui::Look;
using hui::ui::Painter;
using namespace util;

namespace {

constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};   // App::content_rect(); update() is not handed it
constexpr float kTabsH = 60.0f;
constexpr float kRowsGap = 22.0f;     // between the tabs and the rows
constexpr float kFadeH = 40.0f;
constexpr float kRowGap = 10.0f;
constexpr float kTextW = 960.0f;      // what a row's two lines may use
constexpr int kPages = 5;
const char *const kPageNames[kPages] = {"Accounts", "Downloads", "Display", "Service and updates", "About"};

enum class Page { Accounts, Downloads, Display, Service, About };

enum class Id {
	Header,
	Info,
	AccTorBox,
	AccRealDebrid,
	AccPremiumize,
	AccAllDebrid,
	DlFolder,
	DlAutoRemove,
	DlUnpack,
	DlDeleteArchives,
	DlAutoInstall,
	DlDeleteAfterInstall,
	DlConnections,
	DlParallel,
	DlDateOrder,
	DisReduce,
	DisCode,
	SvcCheck,
	SvcInstall,
	TitleUpdate,
	AboutNotes,
	AboutLicences,
	Count,
};

struct Row {
	enum class Kind { Header, Info, Account, Toggle, Stepper, Folder, Action } kind = Kind::Info;
	Id id = Id::Info;
	std::string label;
	std::string detail;       // the second line (Account: the headline's own second line)
	std::string value;        // Info: the right-hand text. Stepper: the value. Folder: the drive. Action: the pill's words.
	bool on = false;          // Toggle
	bool can_dec = false, can_inc = false;   // Stepper
	bool enabled = true;      // Action: the pill acts
	Account account;
	int detail_lines = 1;
	float height = 0.0f;
	// debrid-manager: Task 9. The title's update card: a longer second line, its colour, and a filament under it while a step has
	// a size (-1: none; 2: the step is running with no size, the filament sweeps)
	bool update_card = false;
	UpdateTone tone = UpdateTone::Normal;
	float progress = -1.0f;

	bool focusable() const { return kind != Kind::Header && kind != Kind::Info; }
};

// A sign-in the provider no longer accepts, and a build that can sign in to it
bool signs_in_again(const Account &a) { return a.refused && a.available; }

// What Cross does on an account's row
const char *account_action(const Account &a) {
	if (signs_in_again(a))
		return "Sign in again";
	return a.signed_in ? "Sign out" : a.available ? "Sign in" : "Not available";
}

constexpr float kHeaderDetailH = 46.0f;   // a line of text under a header
float header_height(bool first) { return first ? 48.0f : 78.0f; }

struct Confirm {
	std::string heading, body, yes, no;
	bool danger = false;
};

const char *provider_service_id(SectionId id) { return provider_id(id); }

SectionId account_section(Id id) {
	switch (id) {
	case Id::AccRealDebrid: return SectionId::RealDebrid;
	case Id::AccPremiumize: return SectionId::Premiumize;
	case Id::AccAllDebrid: return SectionId::AllDebrid;
	default: return SectionId::TorBox;
	}
}

Id account_id(SectionId s) {
	switch (s) {
	case SectionId::RealDebrid: return Id::AccRealDebrid;
	case SectionId::Premiumize: return Id::AccPremiumize;
	case SectionId::AllDebrid: return Id::AccAllDebrid;
	default: return Id::AccTorBox;
	}
}

void chevron_h(DrawList &l, float cx, float cy, float half, bool left, Color c) {
	const float dir = left ? -1.0f : 1.0f;
	l.line(cx - dir * half * 0.5f, cy - half, cx + dir * half * 0.5f, cy, 3.0f, c);
	l.line(cx + dir * half * 0.5f, cy, cx - dir * half * 0.5f, cy + half, 3.0f, c);
}

} // namespace

class SettingsSection final : public Section {
public:
	explicit SettingsSection(SectionContext &context)
	    : context_(context),
	      store_(context.results),
	      update_(context.results),
	      card_(context),
	      picker_(context),
	      viewer_(context) {
		for (int i = 0; i < lib::kProviderCount; i++)
			flows_[i] = std::make_unique<SigninFlow>(context.results, provider_service_id(static_cast<SectionId>(i)));
	}

	SectionId id() const override { return SectionId::Settings; }

	void enter() override {
		close_layers();
		page_ = Page::Accounts;
		bar_ = false;
		cell_ = 0;
		first_cell_ = true;
		want_rail_ = false;
		asked_update_ = false;
		scroll_.position.snap(0.0f);
		was_connected_ = context_.source.snapshot()->connected();
		if (was_connected_)
			store_.load();
	}
	void leave() override { close_layers(); }

	bool focusable() const override { return true; }
	bool dialog_open() const override { return code_open_ || confirm_open_ || confirm_amount_ > 0.02f || card_.visible() || picker_.visible() || viewer_.visible(); }
	bool wants_rail() const override { return want_rail_; }
	// L1 and R1 switch the five pages, from the rail (with Settings selected) as well as from the page itself
	Tabs tabs() const override { return {kPages, static_cast<int>(page_)}; }
	void goto_tab(int index, hui::ui::Feedback &fb) override {
		if (index >= 0 && index < kPages)
			goto_page(static_cast<Page>(index), fb);
	}
	std::span<const Hint> hints(bool) const override { return hints_; }
	Rect focus_rect() const override { return focus_rect_; }

	bool back() override {
		if (code_open_) {
			code_open_ = false;
			code_.clear();
			return true;
		}
		if (confirm_open_) {
			confirm_open_ = false;
			return true;
		}
		if (viewer_.is_open())
			return viewer_.back();
		if (picker_.is_open())
			return picker_.back();
		if (card_.is_open()) {
			leave_card();
			return true;
		}
		return dialog_open();
	}

	// A signed-out provider's sign-in card sent the user here: its account is chosen, and the sign-in starts
	void open_accounts(SectionId provider) override {
		close_layers();
		pending_provider_ = provider;
		pending_ = true;
	}

	// The title was updated since What's new was last shown: About, with the release notes open
	void open_whats_new() override {
		close_layers();
		page_ = Page::About;
		bar_ = false;
		first_cell_ = true;
		scroll_.position.snap(0.0f);
		open_notes();
	}

	void update(const SectionFrame &f) override;
	void draw(const SectionDraw &d) const override;

private:
	// ---- rows ----
	void build_rows(const Snapshot &snapshot);
	void add_header(const std::string &label, const std::string &detail = std::string());
	Row &add(Row row);
	float tab_x(int i) const;
	float tab_w(int i) const;
	Rect tab_rect(int i) const { return {kArea.x + tab_x(i), kArea.y, tab_w(i), kTabsH}; }
	Rect rows_area() const { return {kArea.x, kArea.y + kTabsH + kRowsGap, kArea.w, kArea.h - kTabsH - kRowsGap}; }
	float row_top(size_t i) const { return tops_[i]; }
	Rect row_rect(size_t i) const {
		const Rect a = rows_area();
		// inset so the lifted card (FocusDepth scales it up ~3.5%) stays inside the 96 px safe margin
		return {a.x + 28.0f, a.y + tops_[i] - scroll_.offset(), a.w - 56.0f, rows_[i].height};
	}
	int first_focusable() const {
		for (size_t i = 0; i < rows_.size(); i++)
			if (rows_[i].focusable())
				return static_cast<int>(i);
		return -1;
	}

	// ---- doing ----
	bool layer_open() const { return code_open_ || confirm_open_ || card_.is_open() || picker_.is_open() || viewer_.is_open(); }
	void close_layers() {
		code_open_ = false;
		code_.clear();
		confirm_open_ = false;
		if (picker_.is_open())
			picker_.back();
		viewer_.close();
		if (card_.is_open())
			leave_card();
	}
	void toast(const std::string &text, ToastKind kind = ToastKind::Info) { context_.toasts.push(text, kind); }
	void goto_page(Page p, hui::ui::Feedback &fb);
	void activate(const Row &row, hui::ui::Feedback &fb);
	void ask_sign_out(const Account &a, hui::ui::Feedback &fb);
	void step(const Row &row, int delta, bool wrap, hui::ui::Feedback &fb);
	void start_signin(SectionId provider, hui::ui::Feedback &fb);
	void leave_card();
	void ask(Confirm confirm, int kind, SectionId provider, hui::ui::Feedback &fb);
	void run_confirm(hui::ui::Feedback &fb);
	void sign_out(SectionId provider);
	void open_notes();
	void open_licences();
	void build_hints();
	void probe_smp(bool on, float dt);

	void input_page(const SectionFrame &f);
	void input_card(const SectionFrame &f);
	void input_confirm(const SectionFrame &f);

	// ---- drawing ----
	void draw_tabs(const SectionDraw &d) const;
	void draw_rows(const SectionDraw &d) const;
	void draw_row(const SectionDraw &d, size_t index, const Rect &r) const;
	void draw_confirm(const SectionDraw &d) const;
	float draw_pill(DrawList &list, float right, float cy, const std::string &text, bool active, float focus, bool danger = false) const;

	SectionContext &context_;
	SettingsStore store_;
	ServiceUpdate update_;
	// What ShadowMountPlus is doing, asked for (GET installs, without the rescan that the Install section's polling asks for) while
	// the Downloads page is on screen: "Install automatically" says it needs it. Answers counts the settled ones (see smp_requirement).
	inst::Smp smp_;
	int smp_answers_ = 0;
	bool smp_asking_ = false;
	float smp_age_ = 0.0f;
	std::unique_ptr<SigninFlow> flows_[lib::kProviderCount];
	SigninCard card_;
	FolderPicker picker_;
	TextViewer viewer_;

	Page page_ = Page::Accounts;
	bool bar_ = false;              // the pad is on the page strip
	int cell_ = 0;                  // the focused row
	bool first_cell_ = true;
	bool want_rail_ = false;
	bool was_connected_ = false;
	bool asked_update_ = false;
	std::vector<Row> rows_;
	std::vector<float> tops_;
	float content_h_ = 0.0f;
	FocusDepth depth_;
	FocusDepth tab_depth_{kPages};
	hui::ui::SpringRect tab_pill_;
	hui::ui::Scroller scroll_;
	std::array<float, static_cast<size_t>(Id::Count)> toggle_{};
	std::array<bool, static_cast<size_t>(Id::Count)> toggle_ready_{};
	float focus_age_ = 0.0f;
	Rect focus_rect_;
	std::vector<Hint> hints_;
	bool pending_ = false;
	SectionId pending_provider_ = SectionId::TorBox;
	float time_ = 0.0f;

	// the sign-in card
	int card_focus_ = 0;
	SectionId card_provider_ = SectionId::TorBox;
	SigninView card_view_;     // what the card shows (kept after the flow is reset, while the card slides away)

	void input_code(const SectionFrame &f) {
		const int dx = f.pad.nav == hui::Direction::left ? -1 : f.pad.nav == hui::Direction::right ? 1 : 0;
		const int dy = f.pad.nav == hui::Direction::up ? -1 : f.pad.nav == hui::Direction::down ? 1 : 0;
		if (dx || dy) {
			digit_ = (digit_ / 5 + dy + 2) % 2 * 5 + (digit_ % 5 + dx + 5) % 5;
			f.feedback.play(Cue::focus);
		}
		if (f.pad.is_pressed(hui::Action::west) && !code_.empty()) {
			code_.pop_back();
			f.feedback.play(Cue::back);
		}
		if (!f.pad.is_pressed(hui::Action::confirm)) return;
		code_ += "1234567890"[digit_];
		if (code_.size() < 8) {
			f.feedback.play(Cue::select);
			return;
		}
		char digest[65] = {};
		sha256_buf(code_.data(), code_.size(), digest);
		code_.clear();
		if (std::string_view(digest) != "1477a9469e0c5369741c2841e000434e893b3c1d3f3140be33e699f875d76ab2") {
			f.feedback.play(Cue::error);
			toast("Incorrect code. Try again.", ToastKind::Error);
			return;
		}
		code_open_ = false;
		context_.prefs.browse_enabled = true;
		context_.navigation.enable_browse = true;
		f.feedback.play(Cue::select);
	}

	void draw_code(const SectionDraw &d) const {
		auto &list = d.overlay;
		const auto &k = tokens();
		veil(list, 1);
		Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
		glass_panel(list, paint, context_.glass_theme, {610, 326, 700, 428});
		paint.heading("Enter eight-digit code", 960, 400, 36, k.text, Align::center);
		for (int i = 0; i < 8; ++i)
			list.circle(820 + i * 40, 464, 10, i < static_cast<int>(code_.size()) ? k.accent : k.control);
		for (int i = 0; i < 10; ++i) {
			Rect r{666.0f + i % 5 * 120, 524.0f + i / 5 * 96, 108, 80};
			list.rounded_rect(r, 16, i == digit_ ? k.accent : k.raised);
			paint.heading(std::to_string((i + 1) % 10), r.cx(), baseline(r.cy(), 32), 32,
			              i == digit_ ? k.accent_text : k.text, Align::center);
		}
	}

	bool code_open_ = false;
	int digit_ = 0;
	std::string code_;

	// the confirmation
	bool confirm_open_ = false;
	Presence confirm_amount_;
	int confirm_focus_ = 0;
	int confirm_kind_ = 0;     // 0 sign out, 1 install the service update
	SectionId confirm_provider_ = SectionId::TorBox;
	Confirm confirm_;

	// what the folder picker is for
	std::string folder_for_;
};

// ---------- rows ----------

float SettingsSection::tab_w(int i) const { return context_.fonts.semibold.measure(kPageNames[i], 26.0f) + 56.0f; }
float SettingsSection::tab_x(int i) const {
	float x = 0.0f;
	for (int j = 0; j < i; j++)
		x += tab_w(j) + 8.0f;
	return x;
}

Row &SettingsSection::add(Row row) {
	// the height follows what the row says
	const hui::ui::FontRef &regular = context_.fonts.regular;
	switch (row.kind) {
	case Row::Kind::Header: row.height = header_height(rows_.empty()) + (row.detail.empty() ? 0.0f : kHeaderDetailH); break;
	case Row::Kind::Info: row.height = 62.0f; break;
	case Row::Kind::Account: row.height = row.account.detail.empty() ? 112.0f : 142.0f; break;
	default: {
		row.detail_lines = 0;
		if (!row.detail.empty()) {
			const std::vector<std::string> lines = regular.font->wrap(row.detail, 24.0f, kTextW);
			row.detail_lines = static_cast<int>(std::min<size_t>(lines.size(), row.update_card ? 3 : 2));
		}
		row.height = 84.0f + 32.0f * static_cast<float>(std::max(row.detail_lines, 1));
		if (row.detail_lines == 0)
			row.height = 92.0f;
		if (row.update_card && row.progress != -1.0f)
			row.height += 46.0f;   // the filament under the words
		break;
	}
	}
	rows_.push_back(std::move(row));
	return rows_.back();
}

void SettingsSection::add_header(const std::string &label, const std::string &detail) {
	Row r;
	r.kind = Row::Kind::Header;
	r.id = Id::Header;
	r.label = label;
	r.detail = detail;
	add(std::move(r));
}

void SettingsSection::build_rows(const Snapshot &snapshot) {
	rows_.clear();
	const bool connected = snapshot.connected();
	const DownloadSettings &s = store_.value();
	auto info = [&](const std::string &label, const std::string &value) {
		Row r;
		r.kind = Row::Kind::Info;
		r.label = label;
		r.value = value;
		add(std::move(r));
	};
	auto action = [&](Id id, const std::string &label, const std::string &detail, const std::string &pill, bool enabled) {
		Row r;
		r.kind = Row::Kind::Action;
		r.id = id;
		r.label = label;
		r.detail = detail;
		r.value = pill;
		r.enabled = enabled;
		add(std::move(r));
	};
	auto toggle = [&](Id id, const std::string &label, const std::string &detail, bool on, const std::string &note = std::string()) {
		Row r;
		r.kind = Row::Kind::Toggle;
		r.id = id;
		r.label = label;
		r.detail = detail;
		r.on = on;
		r.value = note;   // a chip next to the switch: what the setting needs that is not there
		add(std::move(r));
	};
	auto stepper = [&](Id id, const std::string &label, const std::string &detail, const std::string &value, bool dec, bool inc) {
		Row r;
		r.kind = Row::Kind::Stepper;
		r.id = id;
		r.label = label;
		r.detail = detail;
		r.value = value;
		r.can_dec = dec;
		r.can_inc = inc;
		add(std::move(r));
	};

	switch (page_) {
	case Page::Accounts: {
		if (snapshot.status.has() && !any_provider_signed_in(snapshot))
			add_header("Connect a service", "Choose the service you have an account with. You can add more later.");
		else
			add_header("Connected accounts");
		for (int i = 0; i < lib::kProviderCount; i++) {
			const SectionId sec = static_cast<SectionId>(i);
			Row r;
			r.kind = Row::Kind::Account;
			r.id = account_id(sec);
			r.account = account_for(snapshot, sec);
			r.label = r.account.title;
			add(std::move(r));
		}
		break;
	}
	case Page::Downloads: {
		if (!s.known) {
			info(connected ? "Download settings" : "The service is not connected", connected ? (store_.loading() ? "Loading..." : "Not loaded yet") : "Download settings appear when it is");
			break;
		}
		add_header("Storage");
		{
			Row r;
			r.kind = Row::Kind::Folder;
			r.id = Id::DlFolder;
			r.label = "Download destination";
			r.detail = s.folder.empty() ? std::string("The service's default folder") : s.folder;
			if (s.free >= 0)
				r.detail += "   " + format_free(s.free);
			r.value = drive_label(s.folder);
			add(std::move(r));
		}
		add_header("After downloading");
		toggle(Id::DlAutoRemove, "Automatically remove completed entries",
		       "30 seconds after downloading and unpacking succeed. Saved files stay on disk. Existing completions stay.", s.auto_remove);
		toggle(Id::DlUnpack, "Unpack ZIP and RAR archives", "Incomplete sets and password requests remain in Downloads.", s.unpack);
		toggle(Id::DlDeleteArchives, "Delete archives after successful unpacking", "Only removes archives after their contents have been extracted.", s.delete_archives);
		add_header("Installing");
		toggle(Id::DlAutoInstall, "Install automatically after download",
		       "Packages that finish downloading go straight to the console's installer, even with this title closed. Needs ShadowMountPlus or Kraken Mount. Folders and images wait in Install.",
		       s.auto_install, inst::smp_requirement(smp_, smp_answers_));
		toggle(Id::DlDeleteAfterInstall, "Delete after successful installation",
		       "The downloaded files are removed only once the installation is confirmed. A failed or unconfirmed one keeps them.", s.delete_after_install);
		add_header("Performance");
		{
			const std::vector<int> &conn = connection_options();
			const int ci = option_index(conn, s.connections);
			stepper(Id::DlConnections, "Connections per file", "Apply to downloads that start next.", connections_label(conn[static_cast<size_t>(ci)]), ci > 0,
			        ci + 1 < static_cast<int>(conn.size()));
			const std::vector<int> &par = parallel_options();
			const int pi = option_index(par, s.parallel);
			stepper(Id::DlParallel, "Files at a time", "Apply to downloads that start next.", std::to_string(par[static_cast<size_t>(pi)]), pi > 0,
			        pi + 1 < static_cast<int>(par.size()));
		}
		add_header("Console");
		stepper(Id::DlDateOrder, "Date format", "Used for library dates on all devices.", date_order_label(s.date_order), s.date_order > 0, s.date_order < 1);
		break;
	}
	case Page::Display:
		add_header("Display");
		toggle(Id::DisReduce, "Reduce motion", "Still screens: no fog drift, no shimmer, no scan line and no springs that overshoot.", context_.reduced_motion);
		if (context_.prefs.browse_enabled)
			action(Id::DisCode, "Browse", "Hide this section. Its saved catalog stays on the console.", "Hide", true);
		else
			action(Id::DisCode, "Enter code", "Unlock an optional section on this console.", "Enter", true);
		break;
	case Page::Service: {
		const Health &h = snapshot.daemon.health;
		add_header("Debrid Manager service");
		info("Version", connected && !h.version.empty() ? h.version : "Not connected");
		info("Port", snapshot.daemon.port > 0 ? std::to_string(snapshot.daemon.port) : "Unknown");
		info("Running for", connected && h.uptime_s > 0 ? format_uptime(h.uptime_s) : "Not known");
		const UpdateView &u = update_.view();
		action(Id::SvcCheck, "Check for updates", u.text.empty() ? std::string("Asks GitLab for the newest release.") : u.text, u.phase == UpdatePhase::Checking ? "Checking..." : "Check now",
		       connected && !update_.busy());
		action(Id::SvcInstall, "Install service update",
		       update_.can_install() ? "Version " + u.info.latest + " is ready. The service restarts when it is installed." : "Nothing to install. Check for updates first.",
		       u.phase == UpdatePhase::Installing || u.phase == UpdatePhase::Restarting ? "Installing..." : "Install", connected && update_.can_install());
		add_header("Debrid Manager title");
		{
			const TitleUpdateState t = context_.title_update.state();
			Row r;
			r.kind = Row::Kind::Action;
			r.id = Id::TitleUpdate;
			r.label = t.headline;
			r.detail = t.text;
			r.value = t.pill;
			r.enabled = t.pill_enabled;
			r.update_card = true;
			r.tone = t.tone;
			// a step that runs without a size still shows the filament, sweeping
			r.progress = t.progress >= 0.0f ? t.progress
			             : (t.busy() && t.phase != TitleUpdatePhase::Checking && t.phase != TitleUpdatePhase::WaitingForClose) ? 2.0f
			                                                                                                                  : -1.0f;
			add(std::move(r));
		}
		break;
	}
	case Page::About:
		add_header("Debrid Manager");
		info("Version", std::string(kAppVersion));
		info("Licence", "GPL-3.0-or-later");
		add_header("Read");
		action(Id::AboutNotes, "What's new", "What changed in this version.", "Read", true);
		action(Id::AboutLicences, "Licences", "The notices for the software and assets in this title.", "Read", true);
		break;
	}

	tops_.assign(rows_.size(), 0.0f);
	float y = 0.0f;
	for (size_t i = 0; i < rows_.size(); i++) {
		tops_[i] = y;
		y += rows_[i].height + (rows_[i].kind == Row::Kind::Header ? 0.0f : kRowGap);
	}
	content_h_ = y;
}

// ---------- doing ----------

void SettingsSection::goto_page(Page p, hui::ui::Feedback &fb) {
	if (p == page_)
		return;
	page_ = p;
	cell_ = 0;
	first_cell_ = true;
	scroll_.position.snap(0.0f);
	focus_age_ = 0.0f;
	if (p == Page::Downloads && context_.source.snapshot()->connected())
		store_.load();
	fb.play(Cue::tab);
}

void SettingsSection::start_signin(SectionId provider, hui::ui::Feedback &fb) {
	const int i = static_cast<int>(provider);
	if (i < 0 || i >= lib::kProviderCount)
		return;
	for (int j = 0; j < lib::kProviderCount; j++)
		if (j != i && flows_[j]->active())
			flows_[j]->cancel();
	card_provider_ = provider;
	flows_[i]->start();
	card_view_ = flows_[i]->view();   // what it says now: a card that still says Idle is taken for one that was stopped, and closes
	card_.open(provider);
	card_focus_ = 0;
	fb.play(Cue::modal_open);
}

void SettingsSection::leave_card() {
	const int i = static_cast<int>(card_provider_);
	if (i >= 0 && i < lib::kProviderCount) {
		if (flows_[i]->active())
			flows_[i]->cancel();
		else
			flows_[i]->reset();
	}
	card_.close();
}

void SettingsSection::ask(Confirm confirm, int kind, SectionId provider, hui::ui::Feedback &fb) {
	confirm_ = std::move(confirm);
	confirm_kind_ = kind;
	confirm_provider_ = provider;
	confirm_open_ = true;
	// the safe choice has the focus when the other one removes something
	confirm_focus_ = confirm_.danger ? 1 : 0;
	fb.play(Cue::modal_open);
}

void SettingsSection::sign_out(SectionId provider) {
	const std::string id = provider_service_id(provider);
	const std::string title = section_label(provider);
	context_.results.submit(api::logout(id), [this, title](const ActionResult &r) {
		if (r.reply.ok)
			toast("Signed out of " + title, ToastKind::Success);
		else
			toast(r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error, ToastKind::Error);
		context_.source.refresh();
	});
}

void SettingsSection::run_confirm(hui::ui::Feedback &fb) {
	if (confirm_kind_ == 0) {
		sign_out(confirm_provider_);
		fb.play(Cue::select);
	} else {
		update_.install();
		fb.play(Cue::launch);
	}
}

void SettingsSection::open_notes() {
	std::string text;
	std::vector<std::string> lines;
	if (read_whole_file(context_.app_root + "/assets/dm/release-notes.txt", text, 64 * 1024)) {
		const ReleaseNotes notes = parse_release_notes(text);
		lines = notes.lines;
	}
	if (lines.empty())
		lines.push_back("The release notes are not available in this build.");
	viewer_.open(std::string("What's new in Debrid Manager ") + kAppVersion, lines, 28.0f);
}

void SettingsSection::open_licences() {
	bool missing = false;
	std::vector<std::string> lines = notice_lines(context_.app_root, &missing);
	if (missing || lines.empty())
		lines = {"The licence notices are not available in this build."};
	viewer_.open("Licences", lines, 24.0f);
}

void SettingsSection::step(const Row &row, int delta, bool wrap, hui::ui::Feedback &fb) {
	const DownloadSettings &s = store_.value();
	bool changed = false;
	switch (row.id) {
	case Id::DlConnections: {
		const int next = stepped_option(connection_options(), s.connections, delta, wrap);
		changed = next != s.connections;
		if (changed)
			store_.set_connections(next);
		break;
	}
	case Id::DlParallel: {
		const int next = stepped_option(parallel_options(), s.parallel, delta, wrap);
		changed = next != s.parallel;
		if (changed)
			store_.set_parallel(next);
		break;
	}
	case Id::DlDateOrder: {
		int next = s.date_order + delta;
		if (wrap)
			next = ((next % 2) + 2) % 2;
		next = std::clamp(next, 0, 1);
		changed = next != s.date_order;
		if (changed)
			store_.set_date_order(next);
		break;
	}
	default: break;
	}
	fb.play(changed ? Cue::slider : Cue::error);
}

void SettingsSection::ask_sign_out(const Account &a, hui::ui::Feedback &fb) {
	Confirm c;
	c.heading = std::string("Sign out of ") + a.title + "?";
	c.body = std::string("Sign out of ") + a.title + " and delete its stored key from the console?";
	c.yes = "Sign out";
	c.no = "Cancel";
	c.danger = true;
	ask(std::move(c), 0, a.section, fb);
}

void SettingsSection::activate(const Row &row, hui::ui::Feedback &fb) {
	switch (row.id) {
	case Id::AccTorBox:
	case Id::AccRealDebrid:
	case Id::AccPremiumize:
	case Id::AccAllDebrid: {
		const SectionId sec = account_section(row.id);
		if (!row.account.known) {
			fb.play(Cue::error);
			return;
		}
		if (row.account.signed_in && !signs_in_again(row.account)) {
			ask_sign_out(row.account, fb);
		} else if (!row.account.available) {
			toast(row.account.title + " sign-in is not available in this build.", ToastKind::Info);
			fb.play(Cue::error);
		} else {
			start_signin(sec, fb);
		}
		break;
	}
	case Id::DlFolder:
		picker_.open(store_.value().folder, "Download folder");
		folder_for_ = "settings";
		fb.play(Cue::modal_open);
		break;
	case Id::DlAutoRemove:
		store_.set_auto_remove(!store_.value().auto_remove);
		toggle_cue(fb, store_.value().auto_remove);   // the store shows the new value at once
		break;
	case Id::DlUnpack:
		store_.set_unpack(!store_.value().unpack);
		toggle_cue(fb, store_.value().unpack);   // the store shows the new value at once
		break;
	case Id::DlDeleteArchives:
		store_.set_delete_archives(!store_.value().delete_archives);
		toggle_cue(fb, store_.value().delete_archives);   // the store shows the new value at once
		break;
	case Id::DlAutoInstall:
		store_.set_auto_install(!store_.value().auto_install);
		toggle_cue(fb, store_.value().auto_install);   // the store shows the new value at once
		break;
	case Id::DlDeleteAfterInstall:
		store_.set_delete_after_install(!store_.value().delete_after_install);
		toggle_cue(fb, store_.value().delete_after_install);   // the store shows the new value at once
		break;
	case Id::DlConnections:
	case Id::DlParallel:
	case Id::DlDateOrder: step(row, 1, true, fb); break;
	case Id::DisCode:
		if (context_.prefs.browse_enabled) {
			context_.prefs.browse_enabled = false;
			fb.play(Cue::back);
		} else {
			code_open_ = true;
			digit_ = 0;
			code_.clear();
			fb.play(Cue::modal_open);
		}
		break;
	case Id::DisReduce:
		context_.navigation.reduce_motion = !context_.reduced_motion;
		toggle_cue(fb, !context_.reduced_motion);
		break;
	case Id::SvcCheck:
		if (row.enabled) {
			update_.check(true);
			fb.play(Cue::select);
		} else {
			fb.play(Cue::error);
		}
		break;
	case Id::SvcInstall:
		if (row.enabled) {
			Confirm c;
			c.heading = "Install the update?";
			c.body = "The service downloads version " + update_.view().info.latest + " and restarts to finish, so transfers may stop for a moment. The title reconnects by itself.";
			c.yes = "Install";
			c.no = "Not now";
			ask(std::move(c), 1, SectionId::TorBox, fb);
		} else {
			fb.play(Cue::error);
		}
		break;
	case Id::TitleUpdate: {
		const TitleUpdateState t = context_.title_update.state();
		if (t.close_prompt()) {
			// the update installs once the title is closed, the same way the OPTIONS menu's Close leaves
			context_.navigation.close_title = true;
			fb.play(Cue::select);
		} else if (!row.enabled) {
			fb.play(Cue::error);
		} else if (t.can_install()) {
			context_.title_update.install();
			fb.play(Cue::launch);
		} else if (t.can_check()) {
			context_.title_update.check(true);
			fb.play(Cue::select);
		} else {
			fb.play(Cue::error);
		}
		break;
	}
	case Id::AboutNotes:
		open_notes();
		fb.play(Cue::open);
		break;
	case Id::AboutLicences:
		open_licences();
		fb.play(Cue::open);
		break;
	default: break;
	}
}

// ---------- update ----------

// Asks the service what ShadowMountPlus is doing every 3 seconds while the Downloads page is open (and not at all otherwise)
void SettingsSection::probe_smp(bool on, float dt) {
	if (!on) {
		smp_age_ = 1000.0f;   // the first question is asked at once when the page opens
		smp_answers_ = 0;
		smp_ = inst::Smp();
		return;
	}
	smp_age_ += dt;
	if (smp_asking_ || smp_age_ < 3.0f)
		return;
	smp_asking_ = true;
	smp_age_ = 0.0f;
	context_.results.submit(api::installs(), [this](const ActionResult &r) {
		smp_asking_ = false;
		if (!r.reply.ok)
			return;
		smp_ = inst::parse_installs(r.reply.json).smp;
		smp_answers_++;
	});
}

void SettingsSection::update(const SectionFrame &f) {
	const bool reduced = context_.reduced_motion;
	const Snapshot &snapshot = f.snapshot;
	want_rail_ = false;
	time_ += f.dt;

	// ---- what the service says ----
	const bool connected = snapshot.connected();
	if (connected && !was_connected_)
		store_.load();
	was_connected_ = connected;
	if (connected && !asked_update_) {
		asked_update_ = true;
		update_.check(false);
	}
	update_.observe(snapshot.daemon.health.version);
	const std::string said = update_.take_announcement();
	if (!said.empty())
		toast(said, ToastKind::Info);
	// (the title's own update is stepped by the shell, in every section: it keeps polling while another page is open)
	{
		const std::string err = store_.take_error();
		if (!err.empty())
			toast(err, ToastKind::Error);
		const std::string folder = store_.take_saved_folder();
		if (!folder.empty())
			toast("Downloads now go to " + folder, ToastKind::Success);
		store_.take_saved();
	}
	for (int i = 0; i < lib::kProviderCount; i++) {
		flows_[i]->update(f.dt);
		if (flows_[i]->take_success()) {
			card_provider_ = static_cast<SectionId>(i);
			card_.celebrate();
			context_.navigation.signed_in = card_provider_;
			context_.source.refresh();
			f.feedback.play(Cue::connect);
			f.feedback.rumble(0.30f, 0.22f);
		}
	}

	probe_smp(snapshot.connected() && page_ == Page::Downloads, f.dt);
	build_rows(snapshot);
	const int n = static_cast<int>(rows_.size());
	if (pending_) {
		pending_ = false;
		page_ = Page::Accounts;
		build_rows(snapshot);
		bar_ = false;
		for (int i = 0; i < static_cast<int>(rows_.size()); i++)
			if (rows_[static_cast<size_t>(i)].id == account_id(pending_provider_))
				cell_ = i;
		first_cell_ = false;
		const Account a = account_for(snapshot, pending_provider_);
		if (a.known && (!a.signed_in || a.refused) && a.available)
			start_signin(pending_provider_, f.feedback);
	}
	if (static_cast<int>(rows_.size()) != n || depth_.count() != static_cast<int>(rows_.size()))
		depth_.resize(static_cast<int>(rows_.size()));
	if (first_cell_ && !bar_) {
		const int first = first_focusable();
		if (first >= 0) {
			cell_ = first;
			first_cell_ = false;
		}
	}
	cell_ = std::clamp(cell_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
	if (!rows_.empty() && !rows_[static_cast<size_t>(cell_)].focusable() && !bar_) {
		// the page changed under the focus (settings arrived): the first row that takes it
		const int first = first_focusable();
		cell_ = first >= 0 ? first : 0;
	}

	// ---- the layers, then the page ----
	if (card_.is_open())
		card_view_ = flows_[static_cast<int>(card_provider_)]->view();   // after it closes the card slides away showing what it last said
	if (f.focused) {
		if (code_open_)
			input_code(f);
		else if (confirm_open_)
			input_confirm(f);
		else if (card_.is_open())
			input_card(f);
		else if (!picker_.is_open() && !viewer_.is_open())
			input_page(f);
	}
	picker_.update(f);
	viewer_.update(f);
	{
		std::string chosen;
		if (picker_.take_chosen(chosen) && !chosen.empty()) {
			store_.set_folder(chosen);   // the toast that says it was saved (or not) sounds for it
		}
	}
	card_.update(f.dt, card_view_);
	if (card_.is_open() && card_view_.phase == SigninPhase::Idle && card_.visible())
		card_.close();   // the service stopped it, or it was cancelled elsewhere

	// ---- motion ----
	confirm_amount_.step(confirm_open_, f.dt, reduced);   // debrid-manager: Polish P2 (core/motion.hpp)
	tab_pill_.target(tab_rect(static_cast<int>(page_)));
	if (reduced)
		tab_pill_.snap(tab_rect(static_cast<int>(page_)));
	tab_pill_.update(f.dt);
	tab_depth_.focus(f.focused && bar_ && !layer_open() ? static_cast<int>(page_) : -1);
	tab_depth_.update(f.dt, reduced);
	depth_.focus(f.focused && !bar_ && !layer_open() ? cell_ : -1);
	depth_.update(f.dt, reduced);
	for (size_t i = 0; i < rows_.size(); i++) {
		if (rows_[i].kind != Row::Kind::Toggle)
			continue;
		float &v = toggle_[static_cast<size_t>(rows_[i].id)];
		bool &ready = toggle_ready_[static_cast<size_t>(rows_[i].id)];
		const float target = rows_[i].on ? 1.0f : 0.0f;
		// a toggle that was never shown starts where it is
		if (!ready) {
			v = target;
			ready = true;
		}
		v = reduced ? target : ease_toward(v, target, f.dt, 0.06f);
	}
	if (!rows_.empty()) {
		const Rect a = rows_area();
		const size_t c = static_cast<size_t>(cell_);
		if (!bar_ && rows_[c].focusable())
			scroll_.reveal(tops_[c], tops_[c] + rows_[c].height, a.h, kFadeH + 8.0f, content_h_);
		else if (bar_)
			scroll_.position.target = 0.0f;
	}
	if (reduced)
		scroll_.position.snap(scroll_.position.target);
	scroll_.update(f.dt);
	focus_age_ += f.dt;

	if (bar_) {
		focus_rect_ = tab_rect(static_cast<int>(page_));
	} else if (!rows_.empty()) {
		const Rect c = row_rect(static_cast<size_t>(cell_));
		const float y0 = std::max(c.y, kArea.y), y1 = std::min(c.y + c.h, kArea.y + kArea.h);
		focus_rect_ = {c.x, y0, c.w, std::max(y1 - y0, 0.0f)};
	}
	build_hints();
}

void SettingsSection::input_page(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	if (bar_) {
		const int p = static_cast<int>(page_);
		if (pad.nav == Direction::left) {
			if (p > 0)
				goto_page(static_cast<Page>(p - 1), f.feedback);
			else
				want_rail_ = true;
		} else if (pad.nav == Direction::right && p + 1 < kPages) {
			goto_page(static_cast<Page>(p + 1), f.feedback);
		} else if (pad.nav == Direction::down) {
			const int first = first_focusable();
			if (first >= 0) {
				bar_ = false;
				cell_ = first;
				f.feedback.play(Cue::focus);
			}
		}
		return;
	}
	if (rows_.empty())
		return;
	const int n = static_cast<int>(rows_.size());
	const Row &row = rows_[static_cast<size_t>(cell_)];
	if (pad.nav == Direction::up) {
		int i = cell_ - 1;
		while (i >= 0 && !rows_[static_cast<size_t>(i)].focusable())
			i--;
		if (i >= 0) {
			cell_ = i;
			focus_age_ = 0.0f;
			f.feedback.play(Cue::focus);
		} else {
			bar_ = true;
			f.feedback.play(Cue::focus);
		}
	} else if (pad.nav == Direction::down) {
		int i = cell_ + 1;
		while (i < n && !rows_[static_cast<size_t>(i)].focusable())
			i++;
		if (i < n) {
			cell_ = i;
			focus_age_ = 0.0f;
			f.feedback.play(Cue::focus);
		}
	} else if (pad.nav == Direction::left) {
		if (row.kind == Row::Kind::Stepper)
			step(row, -1, false, f.feedback);
		else
			want_rail_ = true;
	} else if (pad.nav == Direction::right) {
		if (row.kind == Row::Kind::Stepper)
			step(row, 1, false, f.feedback);
	}
	if (pad.is_pressed(Action::confirm) && row.focusable())
		activate(row, f.feedback);
	else if (pad.is_pressed(Action::west) && row.kind == Row::Kind::Account && signs_in_again(row.account))
		ask_sign_out(row.account, f.feedback);
}

void SettingsSection::input_card(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const SigninPhase phase = card_view_.phase;
	const int count = SigninCard::button_count(phase);
	card_focus_ = std::clamp(card_focus_, 0, count - 1);
	if (f.pad.nav == Direction::left && card_focus_ > 0) {
		card_focus_--;
		f.feedback.play(Cue::focus);
	} else if (f.pad.nav == Direction::right && card_focus_ + 1 < count) {
		card_focus_++;
		f.feedback.play(Cue::focus);
	}
	if (!f.pad.is_pressed(Action::confirm))
		return;
	const int i = static_cast<int>(card_provider_);
	if (phase == SigninPhase::Failed && card_focus_ == 0) {
		flows_[i]->start();   // Try again: a new code
		f.feedback.play(Cue::select);
		return;
	}
	if (phase == SigninPhase::Success || phase == SigninPhase::Failed) {
		flows_[i]->reset();
		card_.close();
		f.feedback.play(Cue::select);
		return;
	}
	leave_card();   // Cancel
	f.feedback.play(Cue::back);
}

void SettingsSection::input_confirm(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	if (f.pad.nav == Direction::left && confirm_focus_ > 0) {
		confirm_focus_ = 0;
		f.feedback.play(Cue::focus);
	} else if (f.pad.nav == Direction::right && confirm_focus_ < 1) {
		confirm_focus_ = 1;
		f.feedback.play(Cue::focus);
	}
	if (f.pad.is_pressed(Action::confirm)) {
		if (confirm_focus_ == 0)
			run_confirm(f.feedback);
		else
			f.feedback.play(Cue::back);
		confirm_open_ = false;
	}
}

void SettingsSection::build_hints() {
	hints_.clear();
	if (code_open_) {
		hints_ = {{Button::cross, "Enter digit"}, {Button::square, "Delete"}};
		return;
	}
	if (confirm_open_) {
		hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (viewer_.is_open()) {
		for (const Hint &h : viewer_.hints())
			hints_.push_back(h);
		return;
	}
	if (picker_.is_open()) {
		for (const Hint &h : picker_.hints())
			hints_.push_back(h);
		return;
	}
	if (card_.is_open()) {
		const SigninPhase phase = card_view_.phase;
		if (SigninCard::button_count(phase) > 1)
			hints_.push_back({Button::dpad, "Choose"});
		hints_.push_back({Button::cross, "Select"});
		return;
	}
	if (bar_) {
		hints_.push_back({Button::dpad, "Choose"});   // (L1/R1 "Switch page" is the shell's)
		return;
	}
	if (rows_.empty())
		return;
	const Row &row = rows_[static_cast<size_t>(cell_)];
	switch (row.kind) {
	case Row::Kind::Account:
		hints_.push_back({Button::cross, account_action(row.account)});
		if (signs_in_again(row.account))
			hints_.push_back({Button::square, "Sign out"});
		break;
	case Row::Kind::Toggle: hints_.push_back({Button::cross, row.on ? "Turn off" : "Turn on"}); break;
	case Row::Kind::Stepper:
		hints_.push_back({Button::dpad, "Change"});
		break;
	case Row::Kind::Folder: hints_.push_back({Button::cross, "Choose folder"}); break;
	case Row::Kind::Action:
		switch (row.id) {
		case Id::DisCode: hints_.push_back({Button::cross, context_.prefs.browse_enabled ? "Hide" : "Enter code"}); break;
		case Id::SvcCheck: hints_.push_back({Button::cross, "Check for updates"}); break;
		case Id::SvcInstall: hints_.push_back({Button::cross, "Install"}); break;
		case Id::TitleUpdate: {
			const TitleUpdateState t = context_.title_update.state();
			hints_.push_back({Button::cross, t.close_prompt() ? "Close Debrid Manager" : t.can_install() ? (t.phase == TitleUpdatePhase::Failed ? "Try again" : "Update now") : t.busy() ? "Updating" : "Check for updates"});
			break;
		}
		default: hints_.push_back({Button::cross, "Read"}); break;
		}
		break;
	default: break;
	}
}

// ---------- drawing ----------

float SettingsSection::draw_pill(DrawList &list, float right, float cy, const std::string &text, bool active, float focus, bool danger) const {
	const Tokens &k = tokens();
	const hui::ui::FontRef &font = context_.fonts.semibold;
	const float w = font.measure(text, 24.0f) + 44.0f, h = 48.0f;
	const Rect r{right - w, cy - h / 2.0f, w, h};
	const Color tone = danger ? k.danger : (active ? k.accent : k.muted);
	(void)focus;
	if (active)
		list.bordered_rect(r, h / 2.0f, tone.with_alpha(0.14f), 1.5f, tone.with_alpha(0.85f));
	else
		list.bordered_rect(r, h / 2.0f, k.raised.with_alpha(0.6f), 1.5f, k.line);
	hui::ui::text(list, font, text, r.cx(), baseline(cy, 24.0f), 24.0f, tone, Align::center);
	return r.x;
}

void SettingsSection::draw_tabs(const SectionDraw &d) const {
	const Tokens &k = tokens();
	DrawList &list = d.list;
	Painter paint(list, context_.fonts, context_.theme);
	const Rect p = tab_pill_.value();
	const bool strip_focus = d.focused && bar_ && !layer_open();
	list.rounded_rect(p, p.h / 2.0f, strip_focus ? k.accent : k.raised);
	for (int i = 0; i < kPages; i++) {
		const Rect r = tab_rect(i);
		const float under = smooth01(1.0f - std::fabs(p.cx() - r.cx()) / 90.0f);
		const Color ink = mix(k.muted, strip_focus ? k.accent_text : k.accent, under);
		hui::ui::text(list, context_.fonts.semibold, kPageNames[i], r.cx(), baseline(r.cy(), 26.0f), 26.0f, ink, Align::center);
	}
	paint.focus_ring(p, p.h / 2.0f, strip_focus ? 1.0f : 0.0f);
}

void SettingsSection::draw_row(const SectionDraw &d, size_t index, const Rect &r) const {
	const Tokens &k = tokens();
	const Row &row = rows_[index];
	DrawList &list = d.list;
	const hui::ui::FontRef &semibold = context_.fonts.semibold;
	const hui::ui::FontRef &regular = context_.fonts.regular;

	if (row.kind == Row::Kind::Header) {
		const std::string text = hui::ui::upper(row.label);
		const float by = r.y + r.h - 22.0f - (row.detail.empty() ? 0.0f : kHeaderDetailH);
		list.rounded_rect({r.x + 4.0f, by - 20.0f, 4.0f, 24.0f}, 2.0f, k.accent);
		hui::ui::text(list, semibold, text, r.x + 22.0f, by, 24.0f, k.muted, Align::left, 2.5f);
		if (!row.detail.empty())
			hui::ui::text(list, regular, row.detail, r.x + 22.0f, by + 37.0f, 26.0f, k.text);
		return;
	}
	if (row.kind == Row::Kind::Info) {
		const float cy = r.cy();
		list.rounded_rect({r.x + 4.0f, r.y + r.h - 1.0f, r.w - 8.0f, 1.5f}, 0.75f, k.line.with_alpha(0.55f));
		hui::ui::text(list, regular, row.label, r.x + 22.0f, baseline(cy, 26.0f), 26.0f, k.muted);
		hui::ui::text(list, semibold, fitted(semibold, row.value, 26.0f, r.w - 420.0f), r.x + r.w - 22.0f, baseline(cy, 26.0f), 26.0f, k.text, Align::right);
		return;
	}

	const int i = static_cast<int>(index);
	DepthScope scope(list, r, depth_, i);
	Painter paint(list, context_.fonts, context_.theme);
	const float f = depth_.focused() == i ? std::clamp((depth_.scale(i) - kNeighbourScale) / (kFocusScale - kNeighbourScale), 0.0f, 1.0f) : 0.0f;
	paint.panel(r);
	if (scope.dim() > 0.0f)
		list.rounded_rect(r, context_.theme.radius_card, Color{0.0f, 0.0f, 0.0f, scope.dim()});
	light_surface(list, d.light, r, context_.theme.radius_card);
	paint.focus_ring(r, context_.theme.radius_card, f);

	const float left = r.x + 36.0f;
	const float right = r.x + r.w - 36.0f;
	const bool off = !row.enabled && row.kind == Row::Kind::Action;

	if (row.kind == Row::Kind::Account) {
		const Account &a = row.account;
		const float cy = r.y + 56.0f;
		// the provider's mark in a soft amber disc
		list.circle(left + 30.0f, cy, 30.0f, scope.tint(k.accent.with_alpha(a.signed_in ? 0.16f : 0.07f)));
		list.ring(left + 30.0f, cy, 30.0f, 2.0f, scope.tint(k.accent.with_alpha(a.signed_in ? 0.6f : 0.25f)));
		draw_section_icon(list, context_.fonts, a.section, left + 30.0f, cy, 30.0f, scope.tint(a.signed_in ? k.accent : k.muted));
		const float tx = left + 88.0f;
		hui::ui::text(list, semibold, a.title, tx, r.y + 46.0f, 30.0f, scope.tint(k.text));
		Color tone = k.muted;
		if (a.refused)
			tone = k.danger;
		else if (a.signed_in)
			tone = k.success;
		else if (!a.available)
			tone = k.muted;
		hui::ui::text(list, regular, fitted(regular, a.headline.empty() ? std::string("Checking...") : a.headline, 26.0f, 760.0f), tx, r.y + 84.0f, 26.0f, scope.tint(tone));
		if (!a.detail.empty())
			hui::ui::text(list, regular, fitted(regular, a.detail, 24.0f, 760.0f), tx, r.y + 118.0f, 24.0f, scope.tint(k.muted));
		if (a.known) {
			draw_pill(list, right, r.y + 56.0f, account_action(a), a.available || a.signed_in, f, a.signed_in && !signs_in_again(a));
		}
		return;
	}

	// the two lines of every other card
	const float tcy = row.detail_lines > 0 ? r.y + 38.0f : r.cy();
	Color detail_ink = k.muted;
	if (row.update_card) {
		switch (row.tone) {
		case UpdateTone::Good: detail_ink = k.success; break;
		case UpdateTone::Warning: detail_ink = k.accent; break;
		case UpdateTone::Bad: detail_ink = k.danger; break;
		default: break;
		}
	}
	hui::ui::text(list, semibold, fitted(semibold, row.label, 30.0f, kTextW), left, baseline(tcy, 30.0f), 30.0f, scope.tint(off ? k.muted : k.text));
	if (row.kind == Row::Kind::Toggle && !row.value.empty()) {
		// what the setting needs and does not have: an amber chip after its name (the description below keeps its width)
		const float x = left + std::min(semibold.measure(row.label, 30.0f), kTextW) + 24.0f;
		const float w = semibold.measure(row.value, 24.0f) + 30.0f;
		const Rect c{x, tcy - 18.0f, w, 36.0f};
		chip_fill(list, c, 18.0f, scope.tint(k.accent));
		hui::ui::text(list, semibold, row.value, c.cx(), baseline(c.cy(), 24.0f), 24.0f, scope.tint(k.accent), Align::center);
	}
	if (row.detail_lines > 0) {
		const std::vector<std::string> lines = regular.font->wrap(row.detail, 24.0f, kTextW);
		float y = r.y + 88.0f;
		for (int l = 0; l < row.detail_lines && static_cast<size_t>(l) < lines.size(); l++) {
			std::string text = lines[static_cast<size_t>(l)];
			if (l + 1 == row.detail_lines && lines.size() > static_cast<size_t>(row.detail_lines))
				text = regular.font->fit(text + " ...", 24.0f, kTextW);
			hui::ui::text(list, regular, text, left, y, 24.0f, scope.tint(detail_ink));
			y += 32.0f;
		}
	}
	if (row.update_card && row.progress != -1.0f) {
		FilamentSpec spec;
		spec.look = row.progress > 1.5f ? dl::Look::Indeterminate : dl::Look::Active;
		spec.fraction = std::clamp(row.progress, 0.0f, 1.0f);
		spec.phase = d.time * 150.0f;   // the shimmer travels; d.time stands still under Reduce motion
		spec.rate = 0.5f;
		spec.time = d.time;
		spec.reduced = context_.reduced_motion;
		spec.dim = scope.dim();
		draw_filament_bar(list, left, r.y + r.h - 34.0f, right - left, spec);
	}

	const float cy = row.update_card && row.progress != -1.0f ? r.y + (r.h - 46.0f) / 2.0f : r.cy();
	switch (row.kind) {
	case Row::Kind::Toggle: {
		const Rect t{right - 96.0f, cy - 26.0f, 96.0f, 52.0f};
		paint.toggle(t, toggle_[static_cast<size_t>(row.id)], Look{f, 0.0f, false});
		break;
	}
	case Row::Kind::Stepper: {
		const float box = 190.0f;
		const float bx = right - 44.0f - box - 44.0f;
		const Color on = scope.tint(mix(k.control, k.accent, f)), dim = scope.tint(k.line);
		chevron_h(list, bx + 22.0f, cy, 12.0f, true, row.can_dec ? on : dim);
		list.rounded_rect({bx + 44.0f, cy - 26.0f, box, 52.0f}, 26.0f, scope.tint(k.raised));
		hui::ui::text(list, semibold, row.value, bx + 44.0f + box / 2.0f, baseline(cy, 28.0f), 28.0f, scope.tint(k.text), Align::center);
		chevron_h(list, bx + 44.0f + box + 22.0f, cy, 12.0f, false, row.can_inc ? on : dim);
		break;
	}
	case Row::Kind::Folder: {
		const float left_of_pill = draw_pill(list, right, cy, "Change", true, f);
		const std::string drive = row.value;
		if (!drive.empty()) {
			const float w = semibold.measure(drive, 24.0f) + 30.0f;
			const Rect c{left_of_pill - 16.0f - w, cy - 18.0f, w, 36.0f};
			chip_fill(list, c, 18.0f, scope.tint(k.accent));
			hui::ui::text(list, semibold, drive, c.cx(), baseline(c.cy(), 24.0f), 24.0f, scope.tint(k.accent), Align::center);
		}
		break;
	}
	case Row::Kind::Action: draw_pill(list, right, cy, row.value, row.enabled, f); break;
	default: break;
	}
}

void SettingsSection::draw_rows(const SectionDraw &d) const {
	if (rows_.empty())
		return;
	const Rect a = rows_area();
	const float top = a.y, bottom = a.y + a.h;
	const float x0 = a.x - 24.0f, w = a.w + 48.0f;
	const int focused = depth_.focused();
	// the rows that touch the clip, the focused one last so its lift is not cut by a neighbour
	const auto draw_band = [&](float y0, float y1, float alpha) {
		d.list.push_clip({x0, y0, w, y1 - y0});
		if (alpha < 1.0f)
			d.list.push_opacity(alpha);
		for (int pass = 0; pass < 2; pass++) {
			for (size_t i = 0; i < rows_.size(); i++) {
				if ((static_cast<int>(i) == focused) != (pass == 1))
					continue;
				const Rect r = row_rect(i);
				if (r.y + r.h < y0 - 24.0f || r.y > y1 + 24.0f)
					continue;
				draw_row(d, i, r);
			}
		}
		if (alpha < 1.0f)
			d.list.pop_opacity();
		d.list.pop_clip();
	};
	const float scroll = scroll_.offset();
	const float content_bottom = top + content_h_ - kRowGap - scroll;
	const bool fade_top = scroll > 0.5f;
	const bool fade_bottom = content_bottom > bottom + 0.5f;
	const float solid_top = fade_top ? top + kFadeH : top - 16.0f;
	const float solid_bottom = fade_bottom ? bottom - kFadeH : bottom + 6.0f;
	draw_band(solid_top, solid_bottom, 1.0f);
	constexpr int kBands = 10;
	constexpr float kBand = kFadeH / static_cast<float>(kBands);
	for (int i = 0; i < kBands; i++) {
		const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(kBands);
		const float alpha = 1.0f - t * t * (3.0f - 2.0f * t);
		if (fade_top)
			draw_band(top + kFadeH - static_cast<float>(i + 1) * kBand, top + kFadeH - static_cast<float>(i) * kBand, alpha);
		if (fade_bottom)
			draw_band(bottom - kFadeH + static_cast<float>(i) * kBand, bottom - kFadeH + static_cast<float>(i + 1) * kBand, alpha);
	}
}

void SettingsSection::draw_confirm(const SectionDraw &d) const {
	const Tokens &k = tokens();
	const float a = util::shown(confirm_amount_);
	DrawList &list = d.overlay;
	veil(list, a);
	const float w = 900.0f, inner = w - 80.0f;
	const std::vector<std::string> body_lines = context_.fonts.regular.font->wrap(confirm_.body, 26.0f, inner);
	const float h = 122.0f + 36.0f * static_cast<float>(body_lines.size()) + 28.0f + 64.0f + 40.0f - 6.0f;
	const Rect r{(kScreenW - w) / 2.0f, (kScreenH - h) / 2.0f - 20.0f, w, h};
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	glass_panel(list, paint, context_.glass_theme, r, kGlassCover);
	util::panel_content(list, a);   // the backing leads, the content follows
	const float x = r.x + 40.0f;
	hui::ui::text(list, context_.fonts.display, confirm_.heading, x, r.y + 70.0f, 36.0f, k.text);
	float y = r.y + 122.0f;
	for (const std::string &part : body_lines) {
		hui::ui::text(list, context_.fonts.regular, part, x, y, 26.0f, k.muted);
		y += 36.0f;
	}
	const float by = r.y + r.h - 40.0f - 64.0f;
	const float yw = std::max(220.0f, context_.fonts.semibold.measure(confirm_.yes, 26.0f) + 64.0f);
	const float nw = std::max(220.0f, context_.fonts.semibold.measure(confirm_.no, 26.0f) + 64.0f);
	const Rect yes{x, by, yw, 64.0f};
	const bool yes_on = confirm_focus_ == 0;
	if (confirm_.danger) {
		list.bordered_rect(yes, context_.glass_theme.radius, yes_on ? k.danger : k.danger.with_alpha(0.10f), 1.5f, k.danger.with_alpha(yes_on ? 1.0f : 0.6f));
		hui::ui::text(list, context_.fonts.semibold, confirm_.yes, yes.cx(), baseline(yes.cy(), 26.0f), 26.0f, yes_on ? k.accent_text : k.danger, Align::center);
		paint.focus_ring(yes, context_.glass_theme.radius, yes_on ? 1.0f : 0.0f);
	} else {
		lit_button(list, paint, yes, confirm_.yes, ButtonKind::primary, Look{yes_on ? 1.0f : 0.0f, 0.0f, false});
	}
	lit_button(list, paint, {x + yw + 20.0f, by, nw, 64.0f}, confirm_.no, confirm_.danger ? ButtonKind::primary : ButtonKind::secondary, Look{confirm_focus_ == 1 ? 1.0f : 0.0f, 0.0f, false});
	list.pop_transform();
	list.pop_opacity();
}

void SettingsSection::draw(const SectionDraw &d) const {
	const float under = std::max({card_.shown(), picker_.shown(), viewer_.shown(), smooth01(confirm_amount_)});
	d.list.push_opacity(1.0f - kUnderFade * under);   // the page fades back behind the glass
	draw_tabs(d);
	draw_rows(d);
	d.list.pop_opacity();
	if (confirm_amount_ > 0.005f)
		draw_confirm(d);
	if (card_.visible()) {
		const Account account = account_for(d.snapshot, card_provider_);
		card_.draw(d, card_view_, account, card_focus_);
	}
	picker_.draw(d);
	viewer_.draw(d);
	if (code_open_) draw_code(d);
}

std::unique_ptr<Section> make_settings_section(SectionContext &context) { return std::make_unique<SettingsSection>(context); }

} // namespace dm::ui
