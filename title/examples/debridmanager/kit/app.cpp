#include "../../../ps5/src/platform.h"
#include "../core/i18n.hpp"
#include "app.hpp"

#include "../core/daemon.hpp"
#include "../core/library.hpp"
#include "../core/motion.hpp"
#include "../core/version.hpp"
#include "depth.hpp"
#include "filament.hpp"
#include "icons.hpp"
#include "light_draw.hpp"
#include "sounds.hpp"
#include "theme.hpp"
#include "ui_util.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace dm::ui {

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;
using hui::InputFrame;
using hui::audio::Cue;
namespace tween = hui::tween;

namespace {

constexpr float kW = hui::gfx::kVirtualWidth;
constexpr float kH = hui::gfx::kVirtualHeight;
constexpr float kPi = 3.14159265f;

// The text's baseline for a line of `size` pixels centred vertically on cy
float base(float cy, float size) { return cy + size * 0.36f; }

float smooth01(float t) {
	t = std::clamp(t, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

Color tone_color(Tone tone) {
	const Tokens &k = tokens();
	switch (tone) {
	case Tone::Good: return k.success;
	case Tone::Busy: return k.accent;
	case Tone::Warning: return k.warn;
	case Tone::Bad: return k.danger;
	default: return k.muted;
	}
}

Color toast_color(ToastKind kind) {
	const Tokens &k = tokens();
	switch (kind) {
	case ToastKind::Success: return k.success;
	case ToastKind::Warning: return k.warn;
	case ToastKind::Error: return k.danger;
	default: return k.accent;
	}
}

// The rail's items, separators and the rest of the layout, in the 1920x1080 canvas. Everything sits inside
// the 96 px / 54 px safe margins.
constexpr float kRailX = 96.0f, kRailY = 54.0f, kRailW = 320.0f, kRailH = 880.0f;
constexpr float kContentX = 456.0f;
constexpr float kRight = 1824.0f;
constexpr float kStripH = 64.0f;
constexpr float kHintY = 996.0f;

} // namespace

// ---------- layout ----------

Rect App::rail_rect() { return {kRailX, kRailY, kRailW, kRailH}; }

Rect App::rail_item_rect(int place) const {
	const bool below_the_line = rail_.services() > 0 && place >= rail_.services();
	const float pitch = rail_.items().size() > 8 ? 81.0f : 88.0f;
	const float y = 166.0f + static_cast<float>(place) * pitch + (below_the_line ? 20.0f : 0.0f);
	return {kRailX + 16.0f, y, kRailW - 32.0f, pitch - 8.0f};
}

Rect App::strip_rect() { return {kContentX, kRailY, kRight - kContentX, kStripH}; }

Rect App::content_rect() { return {kContentX, 142.0f, kRight - kContentX, 790.0f}; }

std::vector<App::MenuItem> App::menu_items() const {
	std::vector<MenuItem> items;
	if (!startup_showing()) {
		// what the section on screen offers (not under its own dialog: that one has the pad)
		const Section &section = *sections_[static_cast<size_t>(current_)];
		if (!section.dialog_open())
			for (size_t i = 0; i < section.menu_actions().size(); i++)
				items.push_back({MenuItem::Kind::Section, static_cast<int>(i)});
		items.push_back({MenuItem::Kind::Settings, 0});
	}
	items.push_back({MenuItem::Kind::ReduceMotion, 0});
	items.push_back({MenuItem::Kind::Close, 0});
	return items;
}

Rect App::menu_rect() const {
	const float h = 96.0f + static_cast<float>(menu_items().size()) * 72.0f + 24.0f;
	return {kRight - 520.0f, 134.0f, 520.0f, h};
}

Rect App::menu_row_rect(int index) const {
	const Rect m = menu_rect();
	return {m.x + 16.0f, m.y + 88.0f + static_cast<float>(index) * 72.0f, m.w - 32.0f, 64.0f};
}

// ---------- construction ----------

App::App(hui::app::Context &context, Resources resources, std::shared_ptr<DataSource> source, std::optional<SectionId> first)
    : context_(context),
      res_(resources),
      source_(std::move(source)),
      snapshot_(source_->snapshot()),
      app_root_(res_.app_root),
      prefs_file_(res_.prefs_path),
      loaded_(prefs_file_.load()),
      prefs_(loaded_.value),
      keeper_(prefs_file_, prefs_),
      section_context_{*source_,    context.fonts, graphite_amber(), graphite_amber_glass(), toasts_,        reduced_,
                       results_,    navigation_,   monitor_,         prefs_,                  title_updater_, app_root_,
                       installs_,   images_, res_.prefs_path, res_.backdrop_texture,
                       res_.backdrop_height > 0 ? static_cast<float>(res_.backdrop_width) / static_cast<float>(res_.backdrop_height) : 1.78f},
      sections_(make_sections(section_context_)),
      rail_(prefs_.services, first ? *first : prefs_.provider, prefs_.browse_enabled),
      current_(static_cast<int>(first ? *first : rail_.first())) {
	if (first)
		rail_.touched();   // a preview scene's section: nothing else is chosen
	// debrid-manager: Task 8. What the last run left: Reduce motion. Without a file (the first run, the Mac preview) the settings the
	// program started with stay.
	i18n::apply_preference(prefs_.language, shelf_system_language());
	if (prefs_file_.persistent() && loaded_.ok) {
		context_.settings.reduced_motion = prefs_.reduce_motion;
		context_.settings_changed = true;
	}
	reduced_ = context_.settings.reduced_motion;
	prefs_.reduce_motion = reduced_;
	// debrid-manager: Task 9. A title update starts the next run with a newer version than the one What's new was last shown for:
	// the release notes open once, and the new version is stored. A first run, or the same version, stores it quietly.
	if (prefs_.last_seen_version != kAppVersion) {
		whats_new_pending_ = whats_new_due(prefs_.last_seen_version, kAppVersion);
		if (!whats_new_pending_)
			prefs_.last_seen_version = kAppVersion;
	}
}

App::~App() {
	abort_requests(true);   // release in-flight Browse reads before waiting on their futures
	// debrid-manager: Task 8: what changed in the last moments is saved
	prefs_.reduce_motion = context_.settings.reduced_motion;
	keeper_.flush(prefs_);
}

hui::gfx::Color App::light_color() const {
	const Tokens &k = tokens();
	const hui::gfx::Color rest = hui::gfx::mix(k.control, k.page, 0.35f);   // a quiet slate
	if (celebrate_ <= 0.0f)
		return rest;
	// amber at once, and back to slate over the last moment
	const float weight = std::min(1.0f, celebrate_ / 0.8f);
	return hui::gfx::mix(rest, k.accent, weight);
}

const hui::app::ConceptInfo &App::info() const {
	static const hui::app::ConceptInfo kInfo{
	    "debridmanager",
	    "Shelf 6",
	    "Downloads from your debrid services, on the console",
	    "title/examples/debridmanager/kit/app.cpp",
	    hui::audio::SoundSet::glass,
	    tokens().accent,
	    {},
	};
	return kInfo;
}

void App::enter() {
	sections_[static_cast<size_t>(current_)]->enter();
	source_->set_downloads_open(current() == SectionId::Downloads || current() == SectionId::Install);
}

// debrid-manager: Task 10b. Installs are asked for only while something shows them: the Install section, a finished download's Install
// button (Downloads with a finished job), and the few seconds after a download finishes while its items are looked for
bool App::installs_wanted() const {
	// (and while an install runs, whatever is on screen: the status strip says so, and finishing is noticed)
	if (current() == SectionId::Install || ready_.waiting() || install_activity_.any() || installs_.deletes_waiting())
		return true;
	if (current() == SectionId::Downloads)
		for (const dl::Item &item : monitor_.items())
			if (!item.install && item.phase == dl::Phase::Done)
				return true;
	return false;
}

bool App::atmosphere_ready() const { return res_.atmosphere && res_.atmosphere->ready() && res_.atmosphere_texture != 0; }

// What the atmosphere shader is given this frame: the light (where it is, the focused item for the bloom, the breathing) and the
// slow drift
AtmosphereParams App::atmosphere_params() const {
	AtmosphereParams p;
	p.time = fx_time_;
	const LightBox &box = light_.box();
	p.light_x = box.cx();
	p.light_y = box.cy();
	p.strength = light_gain();
	// the focused item steps forward by kFocusScale: the bloom comes from its lifted edge
	const float grow = (kFocusScale - 1.0f) * 0.5f;
	p.focus_x = box.x - box.w * grow;
	p.focus_y = box.y - box.h * grow;
	p.focus_w = box.w * (1.0f + 2.0f * grow);
	p.focus_h = box.h * (1.0f + 2.0f * grow);
	p.focus_radius = std::min(graphite_amber().radius_card, std::min(box.w, box.h) * 0.5f);
	p.focus_reach = light_.reach();
	p.bloom = light_.bloom();
	p.shell = (1.0f - smooth01(startup_amount_)) * smooth01(shell_in_);
	p.reduced = reduced_;
	p.drift_x = reduced_ ? 0.0f : 36.0f * std::sin(fx_time_ * 2.0f * kPi / 900.0f);
	p.drift_y = reduced_ ? 0.0f : 12.0f * std::sin(fx_time_ * 2.0f * kPi / 700.0f + 1.0f);
	return p;
}

float App::light_gain() const { return reduced_ ? 1.0f : 0.9f + 0.2f * hui::ui::breathe(fx_time_, 6.0f); }

void App::record_offscreen(VkCommandBuffer cmd, std::uint32_t frame) {
	if (atmosphere_ready())
		res_.atmosphere->record(cmd, atmosphere_params());
	// The mark is drawn only while the startup screen is up
	if (res_.mark && res_.mark->ready() && startup_amount_ > 0.01f)
		res_.mark->record(cmd, frame, anim_);
}

// ---------- update ----------

void App::switch_section(int index, bool keep_zone, hui::ui::Feedback &fb) {
	if (index == current_)
		return;
	sections_[static_cast<size_t>(current_)]->leave();
	// debrid-manager: Polish P2. The two sections change places over about 220 ms (a plain fade under Reduce motion)
	if (started_ && !startup_showing()) {
		const bool still_leaving = swap_.leaving() && swap_from_ != index;   // asked again before the new content shows: the old one goes on leaving
		swap_.start(index > current_ ? 1 : -1, reduced_, still_leaving);
		if (!still_leaving)
			swap_from_ = current_;
	}
	current_ = index;
	sections_[static_cast<size_t>(current_)]->enter();
	source_->set_downloads_open(current() == SectionId::Downloads || current() == SectionId::Install);
	if (!keep_zone || !sections_[static_cast<size_t>(current_)]->focusable())
		zone_ = Zone::Rail;
	tab_pulse_ = 1.0f;
	(void)fb;
}

// The list on the left follows the services that are signed in, and the app goes where it says (core/rail.hpp)
void App::update_rail(const InputFrame &input, hui::ui::Feedback &fb) {
	if (!startup_showing() && (input.pressed != 0 || input.nav != hui::Direction::none))
		rail_.touched();
	// Under a dialog of Settings nothing moves: the card that says a sign-in worked is closed first
	if (current() == SectionId::Settings && sections_[static_cast<size_t>(current_)]->dialog_open())
		return;
	const RailModel::Move move = rail_.update(*snapshot_, current());
	if (rail_.ready())
		prefs_.services = rail_.service_list();
	if (move.kind == RailModel::Move::Kind::None)
		return;
	switch_section(static_cast<int>(move.kind == RailModel::Move::Kind::Accounts ? SectionId::Settings : move.section), false, fb);
	if (move.kind == RailModel::Move::Kind::Accounts)
		zone_ = Zone::Content;   // Settings opens on Accounts; a service is chosen there
}

App::LightAim App::light_aim() const {
	if (startup_amount_ > 0.5f)
		return {{960.0f, 380.0f, 0.0f, 0.0f}, 1.0f};
	// a dialog, a panel or the menu over the screen: the light stays where the focus is, much dimmer, under the veil
	const bool covered = menu_.open || update_prompt_.open() || sections_[static_cast<size_t>(current_)]->dialog_open();
	const float dim = covered ? 0.4f : 1.0f;
	if (zone_ == Zone::Content) {
		const Rect r = sections_[static_cast<size_t>(current_)]->focus_rect();
		if (r.w > 0.0f && r.h > 0.0f)
			return {{r.x, r.y, r.w, r.h}, dim};
		const Rect c = content_rect();
		return {{c.cx(), c.cy(), 0.0f, 0.0f}, 0.8f * dim};
	}
	// the rail: the item that has the pad, with a smaller and gentler light
	const Rect item = current_item_rect();
	return {{item.x, item.y, item.w, item.h}, 0.75f * dim};
}

void App::update_effects(float dt) {
	const float omega = graphite_amber().omega;
	// An item that came or went above the current one moves it at once, and its pill with it
	const Rect item = current_item_rect();
	if (pill_services_ != rail_.services() && pill_section_ == current_)
		pill_.snap(item);
	pill_services_ = rail_.services();
	pill_section_ = current_;
	pill_.target(item);
	const Progress downloads = downloads_progress(*snapshot_), installs = installs_progress(*snapshot_, install_activity_);
	ring_.target = downloads.known ? static_cast<float>(downloads.fraction) : 0.0f;
	install_ring_.target = installs.known ? static_cast<float>(installs.fraction) : 0.0f;
	// debrid-manager: Task 7. The ring's shimmer travels at a speed tied to the combined transfer rate: 27 px of radius
	if (!reduced_ && started_)
		ring_phase_ = std::fmod(ring_phase_ + dl::shimmer_speed(snapshot_->summary.speed) / 27.0f * dt, 1.7f * 1000.0f);  // wraps by whole pulse spacings: no jump
	if (!started_ || reduced_) {
		pill_.snap(item);
		ring_.snap(ring_.target);
		install_ring_.snap(install_ring_.target);
		rail_focus_ = zone_ == Zone::Rail ? 1.0f : 0.0f;
	} else {
		pill_.update(dt, omega);
		ring_.update(dt, 10.0f);
		install_ring_.update(dt, 10.0f);
		rail_focus_ = tween::lerp(rail_focus_, zone_ == Zone::Rail ? 1.0f : 0.0f, 1.0f - std::exp(-dt / 0.10f));
	}
	// debrid-manager: the focus light. It rides the spring of a card's lift, so the light and the card arrive together (no more than about
	// 0.1 s behind a steady move); under Reduce motion it goes to the focus at once and does nothing of its own
	const LightAim aim = light_aim();
	light_.aim(aim.box, aim.presence);
	light_.set_gain(light_gain());
	light_.update(dt, !started_ || reduced_);
	rail_depth_.focus(zone_ == Zone::Rail ? current_ : -1);
	rail_depth_.update(dt, !started_ || reduced_);
	tab_pulse_ = std::max(0.0f, tab_pulse_ - dt * 5.0f);
	try_pulse_.update(dt, 6.0f);
	guide_pulse_.update(dt, 6.0f);
}

void App::open_menu(hui::ui::Feedback &fb) {
	menu_.open = true;
	menu_.index = 0;
	menu_.pill.snap(menu_row_rect(0));
	fb.play(Cue::modal_open);
}

void App::close_menu(hui::ui::Feedback &fb) {
	menu_.open = false;
	fb.play(Cue::modal_close);
}

void App::update_menu(const InputFrame &input, hui::ui::Feedback &fb) {
	const std::vector<MenuItem> items = menu_items();
	const int n = static_cast<int>(items.size());
	// the section's own entries can change while the menu is open (the Install list shrinks when an item leaves it): stay on a row
	menu_.index = std::clamp(menu_.index, 0, n - 1);
	if (input.is_pressed(hui::Action::back) || input.is_pressed(hui::Action::menu)) {
		close_menu(fb);
		return;
	}
	if (input.nav == hui::Direction::down && menu_.index + 1 < n) {
		menu_.index++;
		fb.play(Cue::focus);
	} else if (input.nav == hui::Direction::up && menu_.index > 0) {
		menu_.index--;
		fb.play(Cue::focus);
	}
	if (input.is_pressed(hui::Action::confirm)) {
		const MenuItem item = items[static_cast<size_t>(menu_.index)];
		switch (item.kind) {
		case MenuItem::Kind::Section:
			menu_.open = false;
			sections_[static_cast<size_t>(current_)]->run_menu_action(item.action, fb);
			fb.play(Cue::select);
			break;
		case MenuItem::Kind::Settings:
			menu_.open = false;
			switch_section(static_cast<int>(SectionId::Settings), false, fb);
			fb.play(Cue::select);
			break;
		case MenuItem::Kind::ReduceMotion:
			// debrid-manager: Task 8. update() keeps it in the preferences, which are saved when they settle
			context_.settings.reduced_motion = !context_.settings.reduced_motion;
			context_.settings_changed = true;
			toggle_cue(fb, context_.settings.reduced_motion);
			break;
		case MenuItem::Kind::Close:
			close_requested_ = true;
			fb.play(Cue::back);
			break;
		}
	}
}

void App::update_startup(const InputFrame &input, float, hui::ui::Feedback &fb) {
	// Try again is Cross, or Square when Getting started (no payload loader) is the primary button; Circle closes the page
	switch (startup_screen_.update(snapshot_->daemon, input.is_pressed(hui::Action::confirm), input.is_pressed(hui::Action::west),
	                               input.is_pressed(hui::Action::back))) {
	case StartupScreen::Event::Retry:
		source_->retry();
		try_pulse_.trigger();
		fb.play(Cue::select);
		break;
	case StartupScreen::Event::OpenGuide:
		guide_.open(getting_started_title(), getting_started_lines(), 28.0f, true);
		guide_pulse_.trigger();
		fb.play(Cue::modal_open);
		break;
	case StartupScreen::Event::CloseGuide:
		guide_.close();
		fb.play(Cue::back);
		break;
	case StartupScreen::Event::GuideEnded:
		guide_.close();   // the screen carried on by itself (the service answered): the page goes without a sound of its own
		break;
	case StartupScreen::Event::None: break;
	}
}

void App::show_whats_new_once(hui::ui::Feedback &fb) {
	whats_new_pending_ = false;
	prefs_.last_seen_version = kAppVersion;   // stored now: the dialog is shown once
	switch_section(static_cast<int>(SectionId::Settings), false, fb);
	sections_[static_cast<size_t>(SectionId::Settings)]->open_whats_new();
	zone_ = Zone::Content;
	fb.play(Cue::modal_open);
}

// A newer version was found at the start: the app asks whether to update. "Update now" starts it and shows its card in Settings, which
// says how far it is and then asks to close the app; "Not now" leaves everything as it is until the next start.
void App::update_prompt(const InputFrame &input, float dt, hui::ui::Feedback &fb) {
	if (startup_active_)
		update_prompt_.dismiss();   // the service went away, and with it what would do the update
	const bool free = !startup_active_ && !startup_showing() && !menu_.open && !whats_new_pending_ && !sections_[static_cast<size_t>(current_)]->dialog_open();
	UpdatePrompt::Pad pad;
	pad.confirm = input.is_pressed(hui::Action::confirm);
	pad.back = input.is_pressed(hui::Action::back);
	pad.left = input.nav == hui::Direction::left;
	pad.right = input.nav == hui::Direction::right;
	const TitleUpdateState state = title_updater_.state();
	switch (update_prompt_.step(state, free, pad, dt)) {
	case UpdatePrompt::Event::Opened:
		update_question_ = {state.headline, state.text, "Update now", "Not now", false};
		fb.play(Cue::modal_open);
		break;
	case UpdatePrompt::Event::Moved: fb.play(Cue::focus); break;
	case UpdatePrompt::Event::Update:
		title_updater_.install();
		switch_section(static_cast<int>(SectionId::Settings), false, fb);
		sections_[static_cast<size_t>(SectionId::Settings)]->open_update();
		zone_ = Zone::Content;
		fb.play(Cue::launch);
		break;
	case UpdatePrompt::Event::Later: fb.play(Cue::back); break;
	case UpdatePrompt::Event::None: break;
	}
}

void App::update_shell(const InputFrame &input, float dt, hui::ui::Feedback &fb) {
	if (whats_new_pending_ && !menu_.open)
		show_whats_new_once(fb);
	Section &section = *sections_[static_cast<size_t>(current_)];
	InputFrame forward = input;
	const int shown_at_start = current_;

	const bool dialog = section.dialog_open();
	// debrid-manager: L1 and R1 belong to tabbed views: they switch the page of a section that has tabs (Settings), from the rail or from the
	// content, and do nothing anywhere else (up and down on the rail move between sections). Not under a dialog or the sign-in card.
	{
		const int dir = input.is_pressed(hui::Action::page_next) ? 1 : input.is_pressed(hui::Action::page_prev) ? -1 : 0;
		const int target = dir != 0 ? tab_after(section.tabs(), dir, dialog) : -1;
		if (target >= 0)
			section.goto_tab(target, fb);   // its own sound
	}

	Section &now = *sections_[static_cast<size_t>(current_)];
	if (input.is_pressed(hui::Action::back)) {
		BackState state;
		state.dialog_open = now.dialog_open();
		state.zone = zone_;
		state.section_depth = now.depth();
		switch (next_back(state)) {
		case BackAction::CloseDialog:
		case BackAction::SectionBack:
			if (!now.back() && !state.dialog_open)
				zone_ = Zone::Rail;
			fb.play(Cue::back);
			forward.pressed &= ~hui::action_bit(hui::Action::back);
			break;
		case BackAction::FocusRail:
			zone_ = Zone::Rail;
			fb.play(Cue::back);
			forward.pressed &= ~hui::action_bit(hui::Action::back);
			break;
		default: break;
		}
	}

	if (zone_ == Zone::Rail) {
		if (input.nav == hui::Direction::down || input.nav == hui::Direction::up) {
			const SectionId next = rail_.step(current(), input.nav == hui::Direction::down ? 1 : -1);
			if (next != current()) {
				switch_section(static_cast<int>(next), false, fb);
				fb.play(Cue::focus);
			}
		}
		if ((input.is_pressed(hui::Action::confirm) || input.nav == hui::Direction::right) && now.focusable()) {
			zone_ = Zone::Content;
			fb.play(Cue::select);
			forward.pressed &= ~hui::action_bit(hui::Action::confirm);
			forward.nav = hui::Direction::none;
		}
	}

	// debrid-manager: Triangle and Square from the rail do what the section offers there (core/rail_shortcuts.hpp: Search and Sort in a
	// library, Clear finished in Downloads, Look again in Install). Not on a frame that moved the selection, whose section has not
	// updated yet. A shortcut that opened something that takes the pad moves the focus to the content, and the press is not handed on.
	if (zone_ == Zone::Rail && current_ == shown_at_start) {
		struct Press {
			hui::Action pad;
			RailButton button;
		};
		for (const Press press : {Press{hui::Action::north, RailButton::Triangle}, Press{hui::Action::west, RailButton::Square}}) {
			if (!input.is_pressed(press.pad))
				continue;
			const RailAction action = rail_action(current(), now.rail_facts(), press.button);
			if (action == RailAction::None)
				continue;
			zone_ = zone_after_rail_shortcut(now.run_rail_action(action, fb));
			forward.pressed &= ~(hui::action_bit(hui::Action::north) | hui::action_bit(hui::Action::west));
			break;
		}
	}

	// The section always updates; it sees the pad only while it has the focus
	InputFrame seen = zone_ == Zone::Content ? forward : InputFrame{};
	seen.connected = input.connected;
	SectionFrame frame{seen, zone_ == Zone::Content, dt, *snapshot_, fb};
	navigation_.resumed = resumed_;
	resumed_ = false;
	now.update(frame);
	navigation_.resumed = false;
	if (zone_ == Zone::Content && now.wants_rail())
		zone_ = Zone::Rail;
	// debrid-manager: smart space: a section opened a question of its own accord (a queue that did not fit): the pad is its
	if (navigation_.want_focus) {
		navigation_.want_focus = false;
		if (now.dialog_open())
			zone_ = Zone::Content;
	}
	// debrid-manager: a section asked for Settings > Accounts (a library whose sign-in is no longer accepted)
	if (navigation_.accounts) {
		navigation_.accounts = false;
		switch_section(static_cast<int>(SectionId::Settings), false, fb);
		sections_[static_cast<size_t>(SectionId::Settings)]->open_accounts(navigation_.provider);
		zone_ = Zone::Content;   // debrid-manager: Task 8: the account's page has the pad, and the sign-in card is up
		fb.play(Cue::select);
	}
	// debrid-manager: Task 8. Settings > Display changed Reduce motion; an account was signed in
	if (navigation_.enable_browse || prefs_.browse_enabled != (rail_.index_of(SectionId::Browse) >= 0)) {
		rail_.show_browse(prefs_.browse_enabled);
		if (navigation_.enable_browse) {
			switch_section(static_cast<int>(SectionId::Browse), true, fb);
			navigation_.enable_browse = false;
		}
	}
	if (navigation_.reduce_motion) {
		context_.settings.reduced_motion = *navigation_.reduce_motion;
		context_.settings_changed = true;
		reduced_ = context_.settings.reduced_motion;
		navigation_.reduce_motion.reset();
	}
	if (navigation_.signed_in) {
		rail_.account_added(*navigation_.signed_in);
		navigation_.signed_in.reset();
		celebrate_ = 6.0f;
	}
	// debrid-manager: cleaning up. The service accepted a deletion of downloaded files: follow it
	for (int64_t key : navigation_.deletes)
		installs_.expect_delete(key);
	navigation_.deletes.clear();
	// debrid-manager: Task 10b. A finished download's Install button: the Install section opens on that download
	if (navigation_.install) {
		navigation_.install = false;
		switch_section(static_cast<int>(SectionId::Install), false, fb);
		sections_[static_cast<size_t>(SectionId::Install)]->open_install(navigation_.install_job);
		zone_ = Zone::Content;
		fb.play(Cue::select);
	}
	// debrid-manager: Task 9. "Close Debrid Manager to finish the update": the title leaves, as the OPTIONS menu's Close does
	if (navigation_.close_title) {
		navigation_.close_title = false;
		close_requested_ = true;
		fb.play(Cue::back);
	}
}

void App::show_frame_readout(bool on) {
	frame_readout_ = on;
	frame_stats_.clear();
}

void App::note_frame(float ms) {
	// debrid-manager: a frame that took this long means the title was suspended (or stalled) and is back: the libraries on screen look at
	// themselves again if they are old. The framework has no event for coming back to the front, so the gap between frames is the sign.
	constexpr float kAwayMs = 5000.0f;
	if (ms >= kAwayMs)
		resumed_ = true;
	if (!frame_readout_)
		return;
	frame_stats_.push(ms);
	const std::string line = frame_stats_.take_log_line();
	if (!line.empty())
		std::fprintf(stderr, "[Debrid Manager] %s\n", line.c_str());
}

void App::update(const InputFrame &input, float dt, hui::ui::Feedback &feedback) {
	dt = std::min(dt, 0.05f);
	// debrid-manager: Polish P6. L3 and R3 held together for one second show or hide the frame-time readout
	if (frame_hold_.step(input.is_held(hui::Action::l3) && input.is_held(hui::Action::r3), dt)) {
		show_frame_readout(!frame_readout_);
		toggle_cue(feedback, frame_readout_);
	}
	source_->tick(dt);
	snapshot_ = source_->snapshot();
	results_.pump(); // debrid-manager: the answers of the sections' requests reach their handlers
	reduced_ = context_.settings.reduced_motion;
	// debrid-manager: Task 8: the preferences follow what the user has set; the keeper writes them once they hold still
	prefs_.reduce_motion = reduced_;
	for (const auto &section : sections_)
		section->watch(*snapshot_);
	// While the question at the start is open the pad is its own: nothing else sees a press
	const bool asking = update_prompt_.open();
	InputFrame idle;
	idle.connected = input.connected;
	update_rail(asking ? idle : input, feedback);
	keeper_.update(dt, prefs_);
	celebrate_ = std::max(0.0f, celebrate_ - dt);
	time_ += dt;
	if (!reduced_)
		fx_time_ += dt;
	toasts_.update(dt);
	// debrid-manager: Task 7. A transfer that finished, failed or needs something: one toast per change of state (never
	// for what was already so when the title started)
	if (snapshot_->service_epoch != service_epoch_) {
		// The service restarted: its job numbers start again, so "Ready to install" must not go by the old ones
		service_epoch_ = snapshot_->service_epoch;
		ready_ = inst::ReadyWatcher();
	}
	for (const Event &event : monitor_.observe(*snapshot_)) {
		toasts_.push(event.text, event.kind, event.lifetime);
		// debrid-manager: Task 10b. A download finished: look at what it holds for a few seconds, and say "Ready to install" once
		if (event.outcome == Outcome::Finished && event.key.compare(0, 4, "job:") == 0)
			ready_.expect(std::atoi(event.key.c_str() + 4), snapshot_->at_ms);
	}
	// debrid-manager: Task 10b. The installs the service lists: parsed once per answer, said once per download (not while the Install
	// section shows them), and the pictures get their frame's work
	source_->set_installs_wanted(installs_wanted());
	if (installs_.observe(*snapshot_)) {
		install_activity_ = inst::activity_of(inst::counts_of(installs_.value().items));
		for (const std::string &text : ready_.observe(installs_.value(), installs_.at_ms()))
			if (current() != SectionId::Install) {
				toasts_.push(text, ToastKind::Info, 6.0f);
			}
		// debrid-manager: cleaning up. A deletion of downloaded files the user asked for ended: "Freed 12.3 GB", or why not (in any section)
		for (const inst::InstallsMonitor::DeleteNote &note : installs_.take_delete_notes())
			toasts_.push(note.text, note.ok ? ToastKind::Success : ToastKind::Error, note.ok ? 5.0f : 7.0f);
	}
	images_.update(dt);

	// debrid-manager: Task 9. The title's own update runs whatever section is open: it asks GitHub once when the service answers (a newer
	// version brings up the question, see update_prompt()), polls the job while one runs, and says in a toast when the update is ready
	// for the title to close, or failed
	if (snapshot_->connected() && !title_update_asked_) {
		title_update_asked_ = true;
		title_updater_.check(CheckKind::AtStart);
		update_prompt_.begin();
	}
	title_updater_.update(dt);
	{
		const std::string said = title_updater_.take_announcement();
		// In Settings the card says it already (a toast would cover the tab strip): the toast is for the other sections
		if (!said.empty() && current() != SectionId::Settings) {
			const bool bad = title_updater_.state().phase == TitleUpdatePhase::Failed;
			toasts_.push(said, bad ? ToastKind::Error : ToastKind::Info, 7.0f);
		}
	}

	// A replacement that failed leaves the older service running: say so once, in plain words
	const std::string &warning = snapshot_->daemon.warning;
	if (warning != last_warning_) {
		last_warning_ = warning;
		if (!warning.empty()) {
			toasts_.push(warning, ToastKind::Warning, 9.0f);
		}
	}

	// The startup screen runs until the service answers and the strands have merged
	const bool connected = snapshot_->connected();
	const bool failed = snapshot_->daemon.state == DaemonState::Failed;
	if (startup_active_) {
		anim_.update(dt, connected, failed, reduced_);
		// The list on the left is shown with the services in it: that waits for the first status, but not for long
		constexpr float kRailWait = 3.0f;
		rail_wait_ = connected ? rail_wait_ + dt : 0.0f;
		if (connected && anim_.state() == mark::MarkState::Done && (rail_.ready() || rail_wait_ >= kRailWait))
			startup_active_ = false;
	} else if (failed) {
		startup_active_ = true;
		anim_ = mark::MarkAnim();
	}
	const auto settle = [&](float &value, float target, float tau) {
		value = (reduced_ || !started_) ? target : ease_toward(value, target, dt, tau);
		if (std::fabs(value - target) < 0.002f)
			value = target;
	};
	settle(startup_amount_, startup_active_ ? 1.0f : 0.0f, 0.22f);
	settle(failed_amount_, startup_active_ && failed ? 1.0f : 0.0f, 0.30f);
	settle(shell_in_, startup_active_ ? 0.0f : 1.0f, 0.30f);

	// The menu eases open and closed
	menu_.amount.step(menu_.open, dt, reduced_);   // debrid-manager: Polish P2: the same Presence as every other panel
	if (!menu_.open && menu_.amount < 0.005f)
		menu_.amount = 0.0f;
	else if (menu_.open && menu_.amount > 0.995f && std::fabs(menu_.amount.velocity) < 0.02f)
		menu_.amount = 1.0f;
	if (menu_.open) {
		const Rect target = menu_row_rect(menu_.index);
		menu_.pill.target(target);
		if (reduced_)
			menu_.pill.snap(target);
		else
			menu_.pill.update(dt, graphite_amber().omega);
	}

	if (asking) {
		update_shell(idle, dt, feedback);
	} else if (menu_.open) {
		update_menu(input, feedback);
	} else if (input.is_pressed(hui::Action::menu)) {
		open_menu(feedback);
	} else if (startup_showing()) {
		update_startup(input, dt, feedback);
	} else {
		update_shell(input, dt, feedback);
	}
	update_prompt(input, dt, feedback);
	update_prompt_amount_.step(update_prompt_.open(), dt, reduced_);

	// debrid-manager: Polish P5. Every toast that appeared this frame sounds by its kind, wherever it was pushed from (the shell, a
	// section's answer from the service, the title's updater): a failure is the error cue, a success the saved chime. Both are
	// said once, here; the screens that push a toast do not play a cue for it.
	for (const Toast &toast : toasts_.items())
		if (toast.id > last_toast_id_) {
			last_toast_id_ = toast.id;
			const hui::audio::CueEvent cue = toast_cue(toast.kind);
			feedback.play(cue.cue, cue.pitch, cue.pan, cue.gain);
		}

	// debrid-manager: loader help. The Getting started page eases in and out, and scrolls while it has the pad
	{
		const bool has_pad = guide_.is_open() && startup_showing() && !menu_.open;
		InputFrame pad = has_pad ? input : InputFrame{};
		pad.connected = input.connected;
		guide_.update(SectionFrame{pad, has_pad, dt, *snapshot_, feedback});
	}

	update_effects(dt);
	swap_.update(dt);
	started_ = true;
}

// ---------- drawing ----------

void App::draw(hui::app::Frame &frame) const {
	const Tokens &k = tokens();
	frame.backdrop = graphite_amber().backdrop;
	frame.backdrop.time = fx_time_ * 0.35f;
	// A soft vignette over everything: the edges fall into graphite so the text near them stays readable
	frame.post.mode = hui::gfx::BackdropMode::vignette;
	frame.post.colors[0] = Color{0.04f, 0.045f, 0.055f, 1.0f};
	frame.post.params[0] = 0.55f;

	DrawList &list = frame.scene;
	if (atmosphere_ready()) {
		// debrid-manager: Polish P1. The atmosphere shader draws all of it (kit/atmosphere.cpp): the landscape dimmed to about 35% and
		// drifting very slowly (under 1% of the width a minute), the fog, the focus-following amber light and the calm graphite
		// behind the rail and the top strip. It covers the whole canvas, so the kit's own backdrop is not drawn under it.
		frame.backdrop.mode = hui::gfx::BackdropMode::none;
		list.image(res_.atmosphere_texture, {0.0f, 0.0f, kW, kH}, hui::gfx::kFullUv, Color{1.0f, 1.0f, 1.0f, 1.0f});
	} else {
		// The fallback when the pipeline is not ready: the landscape as a picture, and soft blobs for the fog and the light
		if (res_.backdrop_texture) {
			const float dx = reduced_ ? 0.0f : 36.0f * std::sin(fx_time_ * 2.0f * kPi / 900.0f);
			const float dy = reduced_ ? 0.0f : 12.0f * std::sin(fx_time_ * 2.0f * kPi / 700.0f + 1.0f);
			list.image(res_.backdrop_texture, {-kW * 0.02f + dx, -kH * 0.02f + dy, kW * 1.04f, kH * 1.04f}, hui::gfx::kFullUv,
			           Color{0.36f, 0.36f, 0.36f, 0.88f});
		}
		// Calm surfaces for the text: a graphite fog gathers behind the rail and the top strip (the landscape's
		// bright streaks stay visible in the centre and on the right)
		const float shell = (1.0f - smooth01(startup_amount_)) * smooth01(shell_in_);
		if (shell > 0.003f) {
			const Color fog{k.page.r, k.page.g, k.page.b, 1.0f};
			list.shadow({0.0f, -40.0f, 560.0f, kH + 80.0f}, 0.0f, 190.0f, fog.with_alpha(0.94f * shell));
			list.shadow({300.0f, -150.0f, kW - 300.0f, 330.0f}, 0.0f, 150.0f, fog.with_alpha(0.90f * shell));
		}
		// the amber light that follows the focus: the wide glow, and the bloom out of the focused item's edge (the atmosphere shader's
		// two terms, as two soft shapes)
		const AtmosphereParams p = atmosphere_params();
		list.shadow({p.light_x - 470.0f, p.light_y - 290.0f, 940.0f, 580.0f}, 290.0f, 330.0f, k.accent.with_alpha(0.105f * p.strength));
		if (p.bloom > 0.003f)
			list.shadow({p.focus_x, p.focus_y, p.focus_w, p.focus_h}, p.focus_radius, 150.0f * p.focus_reach, k.accent.with_alpha(0.17f * p.bloom));
	}

	const float startup_alpha = smooth01(startup_amount_);
	if (startup_amount_ > 0.003f)
		draw_startup(list, startup_alpha, smooth01(guide_.shown()));
	if (startup_amount_ < 0.997f)
		draw_shell(frame, 1.0f - startup_alpha);

	// Floating panels: toasts and the menu sit on frosted glass
	const bool toasts = !toasts_.empty();
	const bool dialog = !startup_showing() && sections_[static_cast<size_t>(current_)]->dialog_open();
	// debrid-manager: loader help. The Getting started page is a panel of glass over the startup screen
	if (guide_.visible()) {
		EdgeFade fade;
		SectionDraw d{list, frame.overlay, discard_behind_, fade, frame.glass_texture, content_rect(), *snapshot_, true, time_, light_};
		guide_.draw(d);
	}
	const bool asking = update_prompt_amount_ > 0.005f;
	if (asking)
		draw_confirm_panel(frame.overlay, section_context_, frame.glass_texture, update_question_, update_prompt_.focus(), update_prompt_amount_);
	frame.glass = toasts || menu_.amount > 0.01f || dialog || guide_.visible() || asking;
	if (frame.glass) {
		draw_menu(frame.overlay, frame.glass_texture);
		draw_toasts(frame.overlay, frame.glass_texture);
	}
	if (frame_readout_)
		draw_frame_readout(frame.overlay);
}

// debrid-manager: Polish P6. The frame-time readout, top right over everything: average and worst frame over the last two seconds
// and whether one of them missed 16.7 ms. The titles' own colours and fonts: amber when a frame was missed.
void App::draw_frame_readout(DrawList &list) const {
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context_.fonts;
	const FrameStats::Reading r = frame_stats_.reading();
	const Rect box{kRight - 340.0f, 22.0f, 340.0f, 184.0f};
	list.shadow(box, 18.0f, 30.0f, Color{0.0f, 0.0f, 0.0f, 0.35f});
	list.rounded_rect(box, 18.0f, k.card);
	const float left = box.x + 24.0f, right = box.x + box.w - 24.0f;
	hui::ui::text(list, fonts.semibold, "Frame time", left, box.y + 40.0f, 22.0f, k.muted, Align::left);
	const auto ms = [](float v) {
		char b[24];
		std::snprintf(b, sizeof b, "%.1f ms", static_cast<double>(v));
		return std::string(b);
	};
	const Color worst = r.missed ? k.warn : k.text;
	hui::ui::text(list, fonts.regular, "Average", left, box.y + 82.0f, 26.0f, k.muted, Align::left);
	hui::ui::text(list, fonts.semibold, r.valid() ? ms(r.average_ms) : "...", right, box.y + 82.0f, 28.0f, k.text, Align::right);
	hui::ui::text(list, fonts.regular, "Worst", left, box.y + 122.0f, 26.0f, k.muted, Align::left);
	hui::ui::text(list, fonts.semibold, r.valid() ? ms(r.worst_ms) : "...", right, box.y + 122.0f, 28.0f, worst, Align::right);
	const bool missed = r.valid() && r.missed;
	hui::ui::text(list, fonts.regular, missed ? "A frame missed 16.7 ms" : "Every frame on time", left, box.y + 162.0f, 24.0f,
	              missed ? k.warn : k.success, Align::left);
}

// `under`: how far the Getting started page's glass has taken the screen back (0..1); the hint bar stays as it is
void App::draw_startup(DrawList &list, float alpha, float under) const {
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context_.fonts;
	const float fail = smooth01(failed_amount_);
	const StartupText text = startup_text(snapshot_->daemon);
	list.push_opacity(alpha * (1.0f - util::kUnderFade * under));

	// the mark: a 3D image when the program made one, the flat emblem when it did not
	const float size = tween::lerp(700.0f, 560.0f, fail);
	const float cy = tween::lerp(372.0f, 292.0f, fail);
	const float glow = anim_.glow();
	list.shadow({960.0f - 230.0f, cy - 150.0f, 460.0f, 300.0f}, 150.0f, 200.0f, k.accent.with_alpha(0.20f * glow));
	if (res_.mark_texture && res_.mark && res_.mark->ready()) {
		list.image(res_.mark_texture, {960.0f - size / 2, cy - size / 2, size, size}, hui::gfx::kFullUv, Color{1, 1, 1, 1});
	} else {
		draw_mark_flat(list, 960.0f, cy, size * 0.62f, k.accent);
	}

	// the name, what is happening, and why when it failed
	const float name_y = tween::lerp(748.0f, 640.0f, fail);
	hui::ui::text(list, fonts.display, "Shelf 6", 960.0f, name_y, 54.0f, k.text, Align::center);
	const Color headline = text.failed ? k.danger : k.accent;
	if (!text.headline.empty())   // none for the missing payload loader (StartupText::calm)
		hui::ui::text(list, fonts.semibold, text.headline, 960.0f, name_y + 58.0f, 30.0f, headline, Align::center);
	if (!text.failed) {
		hui::ui::paragraph(list, fonts.regular, text.detail, 960.0f, name_y + 104.0f, 26.0f, 900.0f, 36.0f, k.muted, 2, Align::center);
	} else {
		// the reason in a card, and the one thing to do
		list.push_opacity(fail);
		// calm (no payload loader): no headline above, so the card sits right under the name; no warning icon, the message centred in the
		// normal text colour
		const Rect card{960.0f - 480.0f, name_y + (text.calm ? 40.0f : 92.0f), 960.0f, 132.0f};
		hui::ui::Painter paint(list, fonts, graphite_amber());
		paint.panel(card);
		if (text.calm) {
			hui::ui::paragraph(list, fonts.regular, text.detail, 960.0f, card.y + 52.0f, 28.0f, card.w - 96.0f, 38.0f, k.text, 2, Align::center);
		} else {
			draw_warning_icon(list, card.x + 54.0f, card.cy(), 44.0f, k.danger);
			hui::ui::paragraph(list, fonts.regular, text.detail, card.x + 100.0f, card.y + 52.0f, 28.0f, card.w - 140.0f, 38.0f, k.text, 2);
		}
		// the buttons: Getting started (Cross) and Try again (Square) with no payload loader, Try again (Cross) otherwise
		const std::vector<StartupButton> buttons = startup_buttons(snapshot_->daemon);
		const float bw = 300.0f, gap = 24.0f;
		const float total = static_cast<float>(buttons.size()) * bw + static_cast<float>(buttons.size() > 0 ? buttons.size() - 1 : 0) * gap;
		float bx = 960.0f - total / 2.0f;
		for (size_t i = 0; i < buttons.size(); i++) {
			const Rect button{bx, card.y + card.h + 24.0f, bw, 64.0f};
			const bool primary = i == 0;
			hui::ui::Look look;
			look.focus = primary ? 1.0f : 0.0f;
			look.press = buttons[i].action == StartupAction::TryAgain ? try_pulse_.value : guide_pulse_.value;
			paint.button(button, buttons[i].label, primary ? hui::ui::ButtonKind::primary : hui::ui::ButtonKind::secondary, look);
			if (primary)
				paint.focus_ring(button, graphite_amber().radius, 1.0f);
			bx += bw + gap;
		}
		list.pop_opacity();
	}
	list.pop_opacity();
	draw_hints(list, alpha);
}

void App::draw_shell(hui::app::Frame &frame, float alpha) const {
	DrawList &list = frame.scene;
	const float in = smooth01(shell_in_);
	list.push_opacity(alpha * in);
	// the sections: the area is the content rectangle, with a slight rise on entry. While two sections change places (debrid-manager:
	// Polish P2) the one that leaves fades and slides 24 px against the rail's direction and the one that arrives rises 24 px and
	// fades in; the arriving one is drawn last, on top.
	behind_.clear();
	discard_overlay_.clear();
	discard_behind_.clear();
	const float under = 1.0f - util::kUnderFade * smooth01(update_prompt_amount_);   // the section fades back behind the question at the start
	if (swap_.active() && swap_from_ != current_) {
		const Pose out = swap_.outgoing();
		draw_section(frame, swap_from_, out.alpha * under, out.dy, false);
		const Pose arriving = swap_.incoming();
		draw_section(frame, current_, arriving.alpha * under, arriving.dy, true);
	} else {
		draw_section(frame, current_, under, 0.0f, true);
	}
	draw_rail(list, 1.0f);
	draw_strip(list, 1.0f);
	list.pop_opacity();
	draw_hints(list, alpha * in);
}

// One section's content, drawn with `alpha` and `dy`. A section that is leaving (live false) draws no dialogs, and has no focus.
void App::draw_section(hui::app::Frame &frame, int index, float alpha, float dy, bool live) const {
	if (alpha <= 0.002f)
		return;
	DrawList &list = frame.scene;
	const float in = smooth01(shell_in_);
	const Section &section = *sections_[static_cast<size_t>(index)];
	EdgeFade fade;
	SectionDraw d{list, live ? frame.overlay : discard_overlay_, live ? behind_ : discard_behind_, fade, frame.glass_texture, content_rect(), *snapshot_,
	              live && zone_ == Zone::Content, time_, light_};
	const float shift = dy + (1.0f - in) * 18.0f;
	if (alpha < 0.999f)
		list.push_opacity(alpha);
	list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, shift);
	section.draw(d);
	draw_edge_fade(list, fade, shift);
	list.pop_transform();
	if (alpha < 0.999f)
		list.pop_opacity();
}

// debrid-manager: Polish P4. The cut edge of a grid dissolves: the background is laid back over `height` px at the top and/or the
// bottom, in three strips whose opacity follows a smoothstep from nothing on the inside to everything at the edge. The atmosphere's
// image is the whole background, so the strips are exact; the fallback's landscape is not the whole of it (faint blobs are missing).
void App::draw_edge_fade(DrawList &list, const EdgeFade &fade, float dy) const {
	if (fade.height <= 0.0f || (!fade.top && !fade.bottom))
		return;
	const bool atmosphere = atmosphere_ready();
	const std::uint32_t texture = atmosphere ? res_.atmosphere_texture : res_.backdrop_texture;
	if (!texture)
		return;
	// where the picture is drawn: the atmosphere covers the canvas; the landscape is the old drifting, dimmed picture
	Rect picture{0.0f, 0.0f, kW, kH};
	float tone = 1.0f, opacity = 1.0f;
	if (!atmosphere) {
		const AtmosphereParams p = atmosphere_params();
		picture = {-kW * 0.02f + p.drift_x, -kH * 0.02f + p.drift_y, kW * 1.04f, kH * 1.04f};
		tone = 0.36f;
		opacity = 0.88f;
	}
	const auto strip = [&](float y0, float y1, float a0, float a1) {
		const Rect r{fade.area.x, y0, fade.area.w, y1 - y0};
		const Rect uv{(r.x - picture.x) / picture.w, (r.y + dy - picture.y) / picture.h, r.w / picture.w, r.h / picture.h};
		list.image_gradient(texture, r, uv, Color{tone, tone, tone, a0 * opacity}, Color{tone, tone, tone, a1 * opacity});
	};
	const float third = fade.height / 3.0f;
	const float stops[4] = {1.0f, smooth01(2.0f / 3.0f), smooth01(1.0f / 3.0f), 0.0f};
	if (fade.top)
		for (int i = 0; i < 3; i++)
			strip(fade.area.y + static_cast<float>(i) * third, fade.area.y + static_cast<float>(i + 1) * third, stops[i], stops[i + 1]);
	if (fade.bottom) {
		const float edge = fade.area.y + fade.area.h;
		for (int i = 0; i < 3; i++)
			strip(edge - static_cast<float>(i + 1) * third, edge - static_cast<float>(i) * third, stops[i + 1], stops[i]);
	}
}

void App::draw_rail(DrawList &list, float) const {
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context_.fonts;
	const Rect rail = rail_rect();
	const float in = smooth01(shell_in_);
	list.push_transform(1.0f, 0.0f, 0.0f, (1.0f - in) * -36.0f, 0.0f);
	list.shadow({rail.x, rail.y + 8.0f, rail.w, rail.h}, 22.0f, 28.0f, Color{0, 0, 0, 0.45f});
	list.bordered_rect(rail, 22.0f, k.card.with_alpha(0.92f), 1.0f, k.line.with_alpha(0.9f));
	if (zone_ == Zone::Content)
		light_surface(list, light_, rail, 22.0f);   // lit from the side of the content, by the focused card

	// header: the mark and the name
	draw_mark_flat(list, rail.x + 46.0f, rail.y + 56.0f, 46.0f, k.accent);
	hui::ui::text(list, fonts.display, "Shelf 6", rail.x + 80.0f, base(rail.y + 56.0f, 25.0f), 25.0f, k.text);
	list.rounded_rect({rail.x + 20.0f, rail.y + 100.0f, rail.w - 40.0f, 1.5f}, 0.0f, k.line);

	// the amber pill glides to the current section, and stands out with the focused item (focus depth)
	const Rect pill = pill_.value();
	const float on_rail = rail_focus_;
	{
		DepthScope scope(list, pill, rail_depth_, current_);
		list.shadow({pill.x, pill.y + 4.0f, pill.w, pill.h}, 20.0f, 18.0f, k.accent.with_alpha(0.28f * on_rail));
		list.rounded_rect(pill, 20.0f, k.accent.with_alpha(0.16f + 0.80f * on_rail));
		if (on_rail < 0.99f)
			list.bordered_rect(pill, 20.0f, Color{0, 0, 0, 0}, 2.0f, k.accent.with_alpha(0.55f * (1.0f - on_rail)));
	}

	const Progress downloads = downloads_progress(*snapshot_), installs = installs_progress(*snapshot_, install_activity_);
	for (int place = 0; place < static_cast<int>(rail_.items().size()); place++) {
		const SectionId id = rail_.items()[static_cast<size_t>(place)];
		const int i = static_cast<int>(id);
		const Rect r = rail_item_rect(place);
		// the neighbours of the focused item step back and dim a little
		DepthScope scope(list, r, rail_depth_, i);
		// how much of the pill is under this item right now: 1 on it, 0 two items away
		const float under = smooth01(1.0f - std::fabs(pill.cy() - r.cy()) / 70.0f);
		const Color on_pill = mix(k.accent, k.accent_text, on_rail);
		const Color ink = scope.tint(mix(k.muted, on_pill, under));
		const float icon_x = r.x + 36.0f, icon_y = r.cy();
		// the status column: a warning dot and the active count sit on one vertical line at the row's right end
		const float column_x = r.x + r.w - 26.0f;
		draw_section_icon(list, fonts, id, icon_x, icon_y, 44.0f, ink);
		const Progress progress = id == SectionId::Downloads ? downloads : id == SectionId::Install ? installs : Progress();
		if (progress.active > 0) {
			// the aggregate progress ring around the icon, and how many are active
			// debrid-manager: Task 7. The ring is the amber filament bent into a circle (kit/filament.cpp)
			const Color fill = mix(k.accent, k.accent_text, under * on_rail);
			FilamentSpec ring;
			ring.look = dl::Look::Active;
			ring.fraction = id == SectionId::Install ? install_ring_.value : ring_.value;
			ring.phase = ring_phase_;
			ring.rate = dl::rate_class(snapshot_->summary.speed);
			ring.reduced = reduced_;
			draw_filament_ring(list, icon_x, icon_y, 27.0f, ring, under * on_rail);
			list.circle(column_x, icon_y, 16.0f, fill);
			const std::string count = progress.active > 9 ? "9+" : std::to_string(progress.active);
			hui::ui::text(list, fonts.semibold, count, column_x, base(icon_y, 24.0f), 24.0f, mix(k.accent_text, k.accent, under * on_rail), Align::center);
		}
		hui::ui::text(list, fonts.semibold, tr(section_label(id)), r.x + 80.0f, base(r.cy(), 26.0f), 26.0f, scope.tint(mix(k.text, on_pill, under)));
		if (provider_refused(*snapshot_, id)) {
			// every service here is signed in: a dot says that its sign-in is no longer accepted
			list.circle(column_x, r.cy(), 10.0f, mix(k.card, k.accent_text, under * on_rail).with_alpha(under > 0.5f ? 0.9f : 0.0f));
			list.circle(column_x, r.cy(), 7.5f, scope.tint(k.danger));
		}
	}
	// the line between the services and the rest
	if (rail_.services() > 0)
		list.rounded_rect({rail.x + 20.0f, rail_item_rect(rail_.services()).y - 14.0f, rail.w - 40.0f, 1.5f}, 0.0f, k.line);
	list.pop_transform();
}

void App::draw_strip(DrawList &list, float) const {
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context_.fonts;
	const Rect strip = strip_rect();
	const float in = smooth01(shell_in_);
	list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - in) * -20.0f);
	list.shadow({strip.x, strip.y + 6.0f, strip.w, strip.h}, 22.0f, 22.0f, Color{0, 0, 0, 0.35f});
	list.bordered_rect(strip, 22.0f, k.card.with_alpha(0.90f), 1.0f, k.line.with_alpha(0.9f));
	if (zone_ == Zone::Content)
		light_surface(list, light_, strip, 22.0f);

	// the section's title
	hui::ui::text(list, fonts.display, tr(section_label(current())), strip.x + 30.0f, base(strip.cy(), 36.0f), 36.0f, k.text);

	// the service, free space and the transfers, right to left
	const StripText t = strip_text(*snapshot_, install_activity_);
	float x = strip.x + strip.w - 30.0f;
	const float cy = strip.cy();
	const auto separator = [&] {
		list.rounded_rect({x - 18.0f, cy - 13.0f, 2.0f, 26.0f}, 1.0f, k.line);
		x -= 36.0f;
	};
	bool any = false;
	// Each field keeps a slot as wide as its widest text, so the numbers changing never move their neighbours
	// (the UI font has no tabular figures; the slots do the same job)
	const auto slot = [&](const std::string &text, const char *widest) {
		return std::max(fonts.regular.measure(text, 26.0f), fonts.regular.measure(widest, 26.0f));
	};
	if (!t.transfers.empty()) {
		const float w = std::max(slot(t.transfers, "99 active, 999.9 MB/s"), fonts.regular.measure("No active transfers", 26.0f));
		hui::ui::text(list, fonts.regular, t.transfers, x, base(cy, 26.0f), 26.0f, t.transfers_active ? k.accent : k.muted, Align::right);
		x -= w;
		any = true;
	}
	if (!t.space.empty()) {
		if (any)
			separator();
		// debrid-manager: smart space. "179 GB free after downloads" (and a drive's name) is longer than "179 GB free": when it would
		// crowd the section's title, "after queue" says the same shorter, and a name that still does not fit is cut short
		const float title_end = strip.x + 30.0f + fonts.display.measure(tr(section_label(current())), 36.0f) + 48.0f;
		const float fixed = (t.service.empty() ? 0.0f : fonts.regular.measure(t.service, 26.0f) + 22.0f + 18.0f + 36.0f) +
		                    (t.warning.empty() ? 0.0f : fonts.regular.measure("Not updated", 26.0f) + 18.0f + 30.0f + 36.0f);
		const float room = std::max(x - fixed - title_end, fonts.regular.measure("9999 GB free", 26.0f));
		std::string text = t.space;
		if (fonts.regular.measure(text, 26.0f) > room && !t.space_compact.empty())
			text = t.space_compact;
		if (fonts.regular.measure(text, 26.0f) > room)
			text = fonts.regular.font->fit(text, 26.0f, room);
		const float w = slot(text, "9999 GB free");
		hui::ui::text(list, fonts.regular, text, x, base(cy, 26.0f), 26.0f, k.muted, Align::right);
		x -= w;
		any = true;
	}
	if (any)
		separator();
	{
		const Color c = tone_color(t.service_tone);
		const float w = fonts.regular.measure(t.service, 26.0f);
		hui::ui::text(list, fonts.regular, t.service, x, base(cy, 26.0f), 26.0f, k.text, Align::right);
		x -= w + 22.0f;
		const float pulse = t.service_tone == Tone::Busy && !reduced_ ? 0.6f + 0.4f * hui::ui::breathe(fx_time_, 1.4f) : 1.0f;
		list.circle(x, cy, 9.0f, c.with_alpha(0.25f * pulse));
		list.circle(x, cy, 5.5f, c.with_alpha(pulse));
		x -= 18.0f;
	}
	if (!t.warning.empty()) {
		separator();
		const float w = fonts.regular.measure("Not updated", 26.0f);
		hui::ui::text(list, fonts.regular, "Not updated", x, base(cy, 26.0f), 26.0f, k.warn, Align::right);
		x -= w + 18.0f;
		draw_warning_icon(list, x - 12.0f, cy, 30.0f, k.warn);
	}
	list.pop_transform();
}

void App::draw_hints(DrawList &list, float alpha) const {
	const Tokens &k = tokens();
	using hui::ui::Button;
	using hui::ui::Hint;
	// a scrim so the hints read over the landscape
	list.push_opacity(alpha);
	list.gradient_rect({0.0f, kH - 190.0f, kW, 190.0f}, 0.0f, Color{0.04f, 0.045f, 0.055f, 0.0f}, Color{0.04f, 0.045f, 0.055f, 0.78f});

	std::vector<Hint> hints;
	if (startup_showing()) {
		if (guide_.is_open()) {
			for (const Hint &h : guide_.hints())
				hints.push_back(h);
			hints.push_back({Button::circle, "Back"});
		} else {
			for (const StartupButton &b : startup_buttons(snapshot_->daemon))
				hints.push_back({b.pad == StartupPad::Cross ? Button::cross : Button::square, b.label});
		}
		hints.push_back({Button::options, "Menu"});
	} else if (update_prompt_.open()) {
		hints.push_back({Button::dpad, "Choose"});
		hints.push_back({Button::cross, "Select"});
		hints.push_back({Button::circle, "Not now"});
	} else if (menu_.open) {
		hints.push_back({Button::dpad, "Choose"});
		hints.push_back({Button::cross, "Select"});
		hints.push_back({Button::circle, "Close"});
	} else {
		const Section &section = *sections_[static_cast<size_t>(current_)];
		const bool content = zone_ == Zone::Content;
		if (content) {
			for (const Hint &h : section.hints(true))
				hints.push_back(h);
			hints.push_back({Button::circle, section.depth() > 0 || section.dialog_open() ? "Back" : "Sections"});
		} else {
			hints.push_back({Button::dpad, "Choose"});
			if (section.focusable())
				hints.push_back({Button::cross, "Open"});
			// debrid-manager: the shortcuts the rail offers right now (core/rail_shortcuts.hpp), in the content's own words
			for (const RailShortcut &shortcut : rail_shortcuts(current(), section.rail_facts()))
				hints.push_back({shortcut.button == RailButton::Triangle ? Button::triangle : Button::square, shortcut.label});
		}
		// debrid-manager: L1/R1 switch the pages of a tabbed section (Settings) and do nothing elsewhere, nor while a dialog or panel is open
		if (const char *label = tab_hint(section.tabs(), section.dialog_open()))
			hints.push_back({Button::l1, label, Button::r1});
		hints.push_back({Button::options, "Menu"});
	}
	hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
	style.label = k.text.with_alpha(0.86f);
	hui::ui::HintLayout layout;
	layout.size = 38.0f;
	layout.text_size = 26.0f;
	layout.cy = kHintY;
	layout.item_gap = 40.0f;
	hui::ui::draw_hints(list, context_.fonts, style, hints.data(), static_cast<int>(hints.size()), kRight, true, layout);
	// the left end of the bar: the app's name and version
	const std::string name = std::string(kAppName) + " " + kAppVersion;
	hui::ui::text(list, context_.fonts.regular, name, 96.0f, base(kHintY, 24.0f), 24.0f, k.muted);
	list.pop_opacity();
}

void App::draw_toasts(DrawList &list, std::uint32_t glass) const {
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context_.fonts;
	float y = 134.0f;
	for (const Toast &toast : toasts_.items()) {
		const float presence = ToastQueue::presence(toast);
		const float w = 600.0f;
		const std::vector<std::string> lines = fonts.semibold.font->wrap(toast.text, 26.0f, w - 92.0f);
		const int n = static_cast<int>(std::min<size_t>(lines.size(), 5));
		const float h = 36.0f + 34.0f * static_cast<float>(std::max(n, 1));
		const float x = kRight - w + (1.0f - smooth01(presence)) * (w + 60.0f);
		const Rect r{x, y, w, h};
		list.push_opacity(std::clamp(presence * 1.6f, 0.0f, 1.0f));
		hui::ui::Painter paint(list, fonts, graphite_amber_glass(), glass);
		paint.panel(r);
		const Color c = toast_color(toast.kind);
		list.rounded_rect({r.x + 18.0f, r.y + 20.0f, 6.0f, r.h - 40.0f}, 3.0f, c);
		hui::ui::paragraph(list, fonts.semibold, toast.text, r.x + 44.0f, r.y + 20.0f + 26.0f, 26.0f, w - 92.0f, 34.0f, k.text, 5);
		list.pop_opacity();
		y += h + 14.0f;
	}
}

void App::draw_menu(DrawList &list, std::uint32_t glass) const {
	const float a = util::shown(menu_.amount);
	if (a < 0.005f)
		return;
	const Tokens &k = tokens();
	const hui::ui::Fonts &fonts = context_.fonts;
	list.rounded_rect({0.0f, 0.0f, kW, kH}, 0.0f, Color{0.02f, 0.025f, 0.03f, 0.55f * backing_alpha(a)});
	const Rect m = menu_rect();
	util::push_panel(list, m, a, reduced_);
	hui::ui::Painter paint(list, fonts, graphite_amber_glass(), glass);
	paint.panel(m);
	util::panel_content(list, a);
	hui::ui::text(list, fonts.display, "Menu", m.x + 32.0f, m.y + 58.0f, 34.0f, k.text);
	const Rect pill = menu_.pill.value();
	list.shadow({pill.x, pill.y + 4.0f, pill.w, pill.h}, 16.0f, 16.0f, k.accent.with_alpha(0.25f));
	list.rounded_rect(pill, 16.0f, k.accent);
	const std::vector<MenuItem> items = menu_items();
	for (size_t i = 0; i < items.size(); i++) {
		const Rect r = menu_row_rect(static_cast<int>(i));
		const bool focused = static_cast<int>(i) == menu_.index;
		const float under = smooth01(1.0f - std::fabs(pill.cy() - r.cy()) / 60.0f);
		const Color ink = mix(k.text, k.accent_text, under);
		std::string label;
		const char *value = nullptr;
		switch (items[i].kind) {
		case MenuItem::Kind::Section: {
			const std::vector<std::string> own = sections_[static_cast<size_t>(current_)]->menu_actions();
			if (static_cast<size_t>(items[i].action) < own.size())
				label = own[static_cast<size_t>(items[i].action)];
			break;
		}
		case MenuItem::Kind::Settings: label = "Settings"; break;
		case MenuItem::Kind::ReduceMotion:
			label = "Reduce motion";
			value = context_.settings.reduced_motion ? "On" : "Off";
			break;
		case MenuItem::Kind::Close: label = "Close Debrid Manager"; break;
		}
		hui::ui::text(list, fonts.semibold, label, r.x + 24.0f, base(r.cy(), 28.0f), 28.0f, ink);
		if (value)
			hui::ui::text(list, fonts.semibold, value, r.x + r.w - 24.0f, base(r.cy(), 26.0f), 26.0f, mix(k.muted, k.accent_text, under), Align::right);
		(void)focused;
	}
	list.pop_transform();
	list.pop_opacity();
}

} // namespace dm::ui
