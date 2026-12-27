// Debrid Manager - the interface of one rail section.
//
// The shell (app.cpp) owns the rail, the status strip, the hint bar, toasts, the OPTIONS menu, the backdrop and
// the focus light. A section owns what is inside the content area: its pages, its focus, its dialogs. Tasks
// 6 to 10 replace the placeholder (sections.cpp) of each rail entry with the real screen by implementing
// this class; nothing else in the shell changes.
//
// Rules the shell relies on:
//  - update() and draw() run every frame while the section is current, focused or not.
//  - draw() must not change state (the shell may draw twice, for the glass copy).
//  - Everything a section draws sits inside `area` (the 1920x1080 canvas minus the 96/54 px safe margins,
//    the rail, the status strip and the hint bar) except dialogs, which use the overlay list.
//  - Text is at least 24 px. Sounds and rumble go through `feedback`.
//  - Cards and rows that take the pad's focus use focus depth, as the rail does: keep a dm::FocusDepth
//    (core/focus_depth.hpp), call focus(index) and update(dt, context.reduced_motion) in update(), and draw
//    each card inside a DepthScope (depth.hpp). The focused card steps forward (1.035), the others back
//    (0.985) and 8% dimmer, on springs; under Reduce motion the change is instant.
#pragma once

#include "../core/downloads_monitor.hpp"
#include "../core/image_cache.hpp"
#include "../core/motion.hpp"
#include "../core/installs.hpp"
#include "../core/light.hpp"
#include "../core/preferences.hpp"
#include "../core/rail_shortcuts.hpp"
#include "../core/results.hpp"
#include "../core/shell_model.hpp"
#include "../core/source.hpp"
#include "../core/title_update.hpp"
#include "core/input.hpp"
#include "gfx/draw_list.hpp"
#include "ui/feedback.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dm::ui {

// A section asking the shell to go somewhere else (debrid-manager: Task 6). The shell reads it once a frame,
// after the section's update(), and clears it.
struct Navigation {
	bool enable_browse = false;
	bool accounts = false;               // open Settings > Accounts for `provider`
	SectionId provider = SectionId::TorBox;
	// The card of a library whose sign-in is no longer accepted: Settings > Accounts, with the provider chosen
	void open_accounts(SectionId p) {
		accounts = true;
		provider = p;
	}
	// debrid-manager: Task 9. "Close Debrid Manager to finish the update" was chosen: the shell closes the title the way the OPTIONS
	// menu's Close does
	bool close_title = false;
	// debrid-manager: Task 8. An account was signed in (the shell reads it once and clears it): its item appears in the list on the
	// left, and the light bar glows amber for a while
	std::optional<SectionId> signed_in;
	// Settings > Display changed Reduce motion: the shell applies it and keeps it in the preferences
	std::optional<bool> reduce_motion;
	// debrid-manager: smart space. A question opened by itself (a queue that did not fit asks where the rest goes, a minute after the
	// button was pressed): the content takes the pad, so the answer can be given even if the rail had it
	bool want_focus = false;
	// debrid-manager: the title was away (suspended, or stalled for seconds) and is back in front: the shell sets it for a frame and the
	// library screens ask whether what they show is old (core/library_hub.hpp came_back)
	bool resumed = false;
	// debrid-manager: Task 10b. A finished download's Install button: the Install section opens on that download's items
	bool install = false;
	int install_job = 0;
	void open_install(int job_id) {
		install = true;
		install_job = job_id;
	}
	// The service accepted a deletion of downloaded files (its key, delete_key): the shell follows it until the list says how it went,
	// and toasts that
	std::vector<int64_t> deletes;
	void delete_accepted(int64_t key) {
		if ((key & 0xffffffffLL) > 0)
			deletes.push_back(key);
	}
};

// What a section may use. Lives as long as the app; hold references, not copies.
struct SectionContext {
	DataSource &source;                  // the data (the Worker on the console), and where actions go
	const hui::ui::Fonts &fonts;
	const hui::ui::Theme &theme;         // graphite_amber()
	const hui::ui::Theme &glass_theme;   // graphite_amber_glass(): for floating panels on the overlay list
	ToastQueue &toasts;                  // completions and failures slide in at the top right
	const bool &reduced_motion;          // Reduce motion: no shimmer, no scan line, no springs that overshoot
	// debrid-manager: Task 6. Requests go through the router (it is the one caller of take_results(): the shell
	// pumps it once a frame and each answer reaches the handler that asked), and navigation asks the shell to
	// change section.
	ResultRouter &results;
	Navigation &navigation;
	// debrid-manager: Task 7. The transfers the title keeps track of whatever section is on screen: the item list,
	// each item's 60 s speed history, and (in the shell) the toasts for state changes
	const DownloadsMonitor &downloads;
	// debrid-manager: Task 8. The title's own preferences (Reduce motion, and the library's provider, sort and quick
	// filters): sections read them when they open and write the ones they own; the shell saves them when they settle
	Preferences &prefs;
	// What the update card in Settings > Service and updates asks (Task 9 supplies the real one)
	TitleUpdater &title_update;
	// The title's own folder ("/app0" on the console): the notices and the release notes are read from it
	const std::string &app_root;
	// debrid-manager: Task 10b. What the service lists as installable (parsed once per answer; polled only while the Install section or a
	// finished download's Install button is on screen), and the pictures of the Install section (icon0, pic0, pic1)
	const inst::InstallsMonitor &installs;
	ImageCache &images;
	const std::string &prefs_path;
	// The shell's landscape (0: none) and its width / height: the details panel shows it behind its glass when a game has no art
	std::uint32_t backdrop_texture;
	float backdrop_aspect;
};

struct SectionFrame {
	const hui::InputFrame &pad;
	bool focused;                        // the pad belongs to the content (otherwise to the rail)
	float dt;                            // seconds, at most 0.05
	const Snapshot &snapshot;            // the service's state and data
	hui::ui::Feedback &feedback;
};

// debrid-manager: Polish P4. A grid whose cards are cut by the edge of its area says where, and the shell dissolves the cut: it
// lays the background back over `height` px at the top and/or the bottom of `area`, from nothing on the inside to everything at
// the edge. The cards themselves are drawn once, clipped to the area. A section that has no such grid leaves it empty.
struct EdgeFade {
	hui::gfx::Rect area;                 // where the cards are clipped
	float height = 0.0f;                 // how deep the dissolve goes
	bool top = false;                    // cards are cut at the top / bottom edge
	bool bottom = false;
};

struct SectionDraw {
	hui::gfx::DrawList &list;            // the screen
	hui::gfx::DrawList &overlay;         // dialogs and the details panel, above the glass copy
	hui::gfx::DrawList &behind;          // debrid-manager: Polish P3. Full-screen pictures a panel's glass should blur: drawn over the
	                                     // screen and under the glass copy (the Install details' art)
	EdgeFade &fade;                      // debrid-manager: Polish P4. Filled by a section's grid (see EdgeFade)
	std::uint32_t glass_texture;         // for theme.glass surfaces on the overlay list
	hui::gfx::Rect area;                 // the content area
	const Snapshot &snapshot;
	bool focused;
	float time;                          // seconds since the app opened; stands still under Reduce motion
	const FocusLight &light;             // the amber focus light: light_surface() (kit/light_draw.hpp) lights a card's surface with it
};

class Section {
public:
	virtual ~Section() = default;

	virtual SectionId id() const = 0;

	// The section became the current one, or stopped being it
	virtual void enter() {}
	virtual void leave() {}

	// Is there anything to focus? When false, → and ✕ on the rail stay on the rail.
	virtual bool focusable() const { return false; }

	// Every frame, also while another section is on screen: what must not be missed there
	virtual void watch(const Snapshot &snapshot) {}
	virtual void update(const SectionFrame &frame) = 0;
	virtual void draw(const SectionDraw &draw) const = 0;

	// ○ while the content is focused. Return true when a page was closed; false hands focus back to the rail.
	virtual bool back() { return false; }
	// How many pages deep the section is (0: its first page)
	virtual int depth() const { return 0; }
	// A dialog or the details panel is open: ○ closes it before anything else, and L1/R1 are ignored (tabs)
	virtual bool dialog_open() const { return false; }
	// ← at the leftmost control: the section asks for the rail
	virtual bool wants_rail() const { return false; }

	// debrid-manager: L1/R1 switch tabs, and only tabs (never the rail's sections). A section with tabbed pages (Settings) says how many and
	// which is shown (core/shell_model.hpp Tabs, count 0 = none, the default), and goto_tab() shows another one, with its own sound and
	// reset. The shell calls it for L1/R1 whether the pad is on the rail or in the content, except while a dialog is open.
	virtual Tabs tabs() const { return {}; }
	virtual void goto_tab(int index, hui::ui::Feedback &feedback) {}

	// The hints specific to this section (✕ Select, △ Search, ...). The shell adds ○ Back, L1/R1 and OPTIONS.
	virtual std::span<const hui::ui::Hint> hints(bool focused) const { return {}; }
	// The rectangle of what has focus (the card, row, chip or tab, in canvas pixels, as laid out: not the lifted one), for the amber light
	// to follow and to bloom around. A zero-size rect: no preference.
	virtual hui::gfx::Rect focus_rect() const { return {}; }

	// debrid-manager: Triangle and Square from the rail (core/rail_shortcuts.hpp decides which shortcut each section has). The facts it reads
	// about this section right now (every one false while a dialog or panel is open), and the running of the shortcut it chose: the same
	// code, sounds included, as the button does in the content. Done: it acted and opened nothing; NeedsFocus: it opened something
	// that takes the pad, so the shell moves the focus to the content.
	virtual RailFacts rail_facts() const { return {}; }
	virtual RailResult run_rail_action(RailAction action, hui::ui::Feedback &feedback) { return RailResult::None; }

	// debrid-manager: the entries this section adds to the OPTIONS menu, above Settings ("Go to top"); the list should not change while
	// the menu is open. Choosing one calls run_menu_action(index) and closes the menu.
	virtual std::vector<std::string> menu_actions() const { return {}; }
	virtual void run_menu_action(int index, hui::ui::Feedback &feedback) {}

	// A signed-out provider asked for its account page: Settings > Accounts with `provider` chosen. Only the
	// Settings section acts on it (debrid-manager: Task 6; the placeholder just records it until Task 8).
	virtual void open_accounts(SectionId provider) {}
	// debrid-manager: Task 9. The title was updated since What's new was last shown: the release notes open (Settings only)
	virtual void open_whats_new() {}
	// "Update now" was chosen in the question at the start: the update's card has the pad (Settings only)
	virtual void open_update() {}
	// debrid-manager: Task 10b. A finished download's Install button: open on the items of that download (Install section only)
	virtual void open_install(int job_id) {}
};

// The six sections in rail order. Today each is a placeholder with an empty state; the real ones replace
// the entries here (sections.cpp) as Tasks 6 to 10 land.
std::vector<std::unique_ptr<Section>> make_sections(SectionContext &context);

} // namespace dm::ui
