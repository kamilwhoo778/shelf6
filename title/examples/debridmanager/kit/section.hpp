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
#include "../core/results.hpp"
#include "../core/shell_model.hpp"
#include "../core/source.hpp"
#include "core/input.hpp"
#include "gfx/draw_list.hpp"
#include "ui/feedback.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"
#include "ui/theme.hpp"
#include "ui/widgets.hpp"

#include <memory>
#include <span>
#include <vector>

namespace dm::ui {

// A section asking the shell to go somewhere else (debrid-manager: Task 6). The shell reads it once a frame,
// after the section's update(), and clears it.
struct Navigation {
	bool accounts = false;               // open Settings > Accounts for `provider`
	SectionId provider = SectionId::TorBox;
	// A signed-out provider's sign-in card: Settings > Accounts, with the provider chosen
	void open_accounts(SectionId p) {
		accounts = true;
		provider = p;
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
};

struct SectionFrame {
	const hui::InputFrame &pad;
	bool focused;                        // the pad belongs to the content (otherwise to the rail)
	float dt;                            // seconds, at most 0.05
	const Snapshot &snapshot;            // the service's state and data
	hui::ui::Feedback &feedback;
};

struct SectionDraw {
	hui::gfx::DrawList &list;            // the screen
	hui::gfx::DrawList &overlay;         // dialogs and the details panel, above the glass copy
	std::uint32_t glass_texture;         // for theme.glass surfaces on the overlay list
	hui::gfx::Rect area;                 // the content area
	const Snapshot &snapshot;
	bool focused;
	float time;                          // seconds since the app opened; stands still under Reduce motion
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

	virtual void update(const SectionFrame &frame) = 0;
	virtual void draw(const SectionDraw &draw) const = 0;

	// ○ while the content is focused. Return true when a page was closed; false hands focus back to the rail.
	virtual bool back() { return false; }
	// How many pages deep the section is (0: its first page)
	virtual int depth() const { return 0; }
	// A dialog or the details panel is open: ○ closes it before anything else, and L1/R1 are ignored
	virtual bool dialog_open() const { return false; }
	// ← at the leftmost control: the section asks for the rail
	virtual bool wants_rail() const { return false; }

	// The hints specific to this section (✕ Select, △ Search, ...). The shell adds ○ Back, L1/R1 and OPTIONS.
	virtual std::span<const hui::ui::Hint> hints(bool focused) const { return {}; }
	// The centre of what has focus, for the amber light to follow. A zero-size rect: no preference.
	virtual hui::gfx::Rect focus_rect() const { return {}; }

	// A signed-out provider asked for its account page: Settings > Accounts with `provider` chosen. Only the
	// Settings section acts on it (debrid-manager: Task 6; the placeholder just records it until Task 8).
	virtual void open_accounts(SectionId provider) {}
};

// The six sections in rail order. Today each is a placeholder with an empty state; the real ones replace
// the entries here (sections.cpp) as Tasks 6 to 10 land.
std::vector<std::unique_ptr<Section>> make_sections(SectionContext &context);

} // namespace dm::ui
