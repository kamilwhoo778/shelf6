// Triangle and Square from the left menu (the rail). GPU-free and host-tested; kit/app.cpp asks it what the rail offers and what
// a press does, and the sections (kit/section.hpp) report the facts it reads and run the action.
//
// A button that belongs to the whole section works straight from the rail, for the section the rail has selected. A button that
// belongs to an item stays in the content, so a press on the rail never acts on something the user cannot see:
//
//   TorBox, Real-Debrid, Premiumize   Triangle Search, Square Sort (a signed-in library whose list is usable)
//   Downloads                         Triangle Clear finished (something finished to clear); Square is "More" for an item
//   Install                           Triangle Look again; Square is the focused item's action
//   Settings                          nothing
//
// A shortcut that opens something that takes the pad (the keyboard, the Sort list, a question) moves the focus to the content, so
// ○ closes it and returns as it does for one opened there; one that opens nothing leaves the focus on the rail.
#pragma once

#include "shell_model.hpp"

#include <vector>

namespace dm {

enum class RailButton { Triangle, Square };

enum class RailAction { None, Search, Sort, ClearFinished, LookAgain, Refresh };

// What running a shortcut did
enum class RailResult {
	None,        // nothing: the section had no such shortcut
	Done,        // it acted and opened nothing: the focus stays on the rail
	NeedsFocus,  // it opened something that takes the pad: the focus moves to the content
};

// What the sections tell the shell about themselves. Each is false while a dialog or panel of the section is open (or still
// closing), so a shortcut never opens a second one on top.
struct RailFacts {
	bool library_ready = false;   // a provider library: signed in, the service answers, the list usable (where the content offers Sort and Search)
	bool clear_finished = false;  // Downloads: the service answers and there are finished entries to clear
	bool look_again = false;      // Install: the service answers
	bool search_screen = false;   // Search: ready to open the keyboard or refresh (no dialog open)
	bool search_busy = false;     // can still edit the query while a search is running
};

// One shortcut as the hint bar shows it
struct RailShortcut {
	RailButton button = RailButton::Triangle;
	RailAction action = RailAction::None;
	const char *label = "";   // the same words as in the content's own hints
};

inline const char *rail_action_label(RailAction action) {
	switch (action) {
	case RailAction::Search: return "Search";
	case RailAction::Sort: return "Sort";
	case RailAction::ClearFinished: return "Clear finished";
	case RailAction::LookAgain: return "Look again";
	case RailAction::Refresh: return "Refresh";
	case RailAction::None: break;
	}
	return "";
}

// What `button` does on the rail while `id` is selected
inline RailAction rail_action(SectionId id, const RailFacts &facts, RailButton button) {
	if (is_provider(id) && facts.library_ready)
		return button == RailButton::Triangle ? RailAction::Search : RailAction::Sort;
	if (id == SectionId::Downloads && facts.clear_finished && button == RailButton::Triangle)
		return RailAction::ClearFinished;
	if (id == SectionId::Install && facts.look_again && button == RailButton::Triangle)
		return RailAction::LookAgain;
	if ((id == SectionId::Search || id == SectionId::Browse) && facts.search_screen) {
		if (button == RailButton::Triangle)
			return RailAction::Search;
		return facts.search_busy ? RailAction::None : RailAction::Refresh;
	}
	return RailAction::None;
}

// The shortcuts on offer right now, in the order the hint bar lists them (Sort before Search, as in the library's own hints)
inline std::vector<RailShortcut> rail_shortcuts(SectionId id, const RailFacts &facts) {
	std::vector<RailShortcut> out;
	for (const RailButton button : {RailButton::Square, RailButton::Triangle}) {
		const RailAction action = rail_action(id, facts, button);
		if (action != RailAction::None)
			out.push_back({button, action, rail_action_label(action)});
	}
	return out;
}

// Where the pad is after a shortcut ran
inline Zone zone_after_rail_shortcut(RailResult result) { return result == RailResult::NeedsFocus ? Zone::Content : Zone::Rail; }

} // namespace dm
