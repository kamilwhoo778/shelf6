// Triangle and Square from the left menu (core/rail_shortcuts.hpp): which shortcut each section offers there, the hints that say so,
// and where the pad is afterwards (and what ○ then does). kit/app.cpp reads exactly these functions.
#include "check.hpp"
#include "rail_shortcuts.hpp"

#include <string>

using namespace dm;

namespace {

RailFacts library_ready() {
	RailFacts f;
	f.library_ready = true;
	return f;
}
RailFacts finished() {
	RailFacts f;
	f.clear_finished = true;
	return f;
}
RailFacts looking() {
	RailFacts f;
	f.look_again = true;
	return f;
}
RailFacts everything() {
	RailFacts f;
	f.library_ready = f.clear_finished = f.look_again = true;
	return f;
}

const SectionId kProviders[] = {SectionId::TorBox, SectionId::RealDebrid, SectionId::Premiumize, SectionId::AllDebrid};

// A section as the shell sees it: what it offers, whether a dialog is open, and what running an action opens
struct FakeSection {
	RailFacts facts;
	bool dialog = false;
	int depth = 0;
	bool asks_before_clearing = false;   // Downloads can ask "Clear finished downloads?" first (kConfirmClear)
	std::vector<RailAction> ran;
	// Search and Sort open a panel, and so does Clear finished when it asks first; Look again, and Clear finished without a question, open nothing
	RailResult run(RailAction action) {
		ran.push_back(action);
		if (action == RailAction::Search || action == RailAction::Sort || (action == RailAction::ClearFinished && asks_before_clearing)) {
			dialog = true;
			return RailResult::NeedsFocus;
		}
		return RailResult::Done;
	}
};

// The shell's rail step for one press, from the pure parts: the section the rail has selected, the zone, the press
RailResult press(SectionId id, FakeSection &section, Zone &zone, RailButton button) {
	if (zone != Zone::Rail)
		return RailResult::None;
	const RailAction action = rail_action(id, section.facts, button);
	if (action == RailAction::None)
		return RailResult::None;
	const RailResult result = section.run(action);
	zone = zone_after_rail_shortcut(result);
	return result;
}

BackAction back(const FakeSection &section, Zone zone) {
	BackState state;
	state.dialog_open = section.dialog;
	state.zone = zone;
	state.section_depth = section.depth;
	return next_back(state);
}

} // namespace

TEST(library_offers_search_and_sort_when_signed_in_and_usable) {
	for (const SectionId id : kProviders) {
		CHECK(rail_action(id, library_ready(), RailButton::Triangle) == RailAction::Search);
		CHECK(rail_action(id, library_ready(), RailButton::Square) == RailAction::Sort);
	}
}

TEST(library_signed_out_or_loading_without_sign_in_offers_nothing) {
	// the section reports library_ready = false in those states; nothing is offered, whatever else is true
	RailFacts none;
	none.clear_finished = true;
	none.look_again = true;
	for (const SectionId id : kProviders) {
		CHECK(rail_action(id, none, RailButton::Triangle) == RailAction::None);
		CHECK(rail_action(id, none, RailButton::Square) == RailAction::None);
		CHECK(rail_shortcuts(id, none).empty());
	}
}

TEST(downloads_offers_clear_finished_on_triangle_only) {
	CHECK(rail_action(SectionId::Downloads, finished(), RailButton::Triangle) == RailAction::ClearFinished);
	// Square is "More" for an item: content only
	CHECK(rail_action(SectionId::Downloads, finished(), RailButton::Square) == RailAction::None);
}

TEST(downloads_without_finished_entries_offers_nothing) {
	RailFacts f = everything();
	f.clear_finished = false;
	CHECK(rail_action(SectionId::Downloads, f, RailButton::Triangle) == RailAction::None);
	CHECK(rail_action(SectionId::Downloads, f, RailButton::Square) == RailAction::None);
	CHECK(rail_shortcuts(SectionId::Downloads, f).empty());
	CHECK(rail_shortcuts(SectionId::Downloads, RailFacts()).empty());
}

TEST(install_offers_look_again_on_triangle_only) {
	CHECK(rail_action(SectionId::Install, looking(), RailButton::Triangle) == RailAction::LookAgain);
	// Square is the focused item's action: content only
	CHECK(rail_action(SectionId::Install, looking(), RailButton::Square) == RailAction::None);
	CHECK(rail_action(SectionId::Install, RailFacts(), RailButton::Triangle) == RailAction::None);
}

TEST(settings_offers_nothing_whatever_the_facts) {
	CHECK(rail_action(SectionId::Settings, everything(), RailButton::Triangle) == RailAction::None);
	CHECK(rail_action(SectionId::Settings, everything(), RailButton::Square) == RailAction::None);
	CHECK(rail_shortcuts(SectionId::Settings, everything()).empty());
}

TEST(live_search_can_edit_but_not_refresh_while_waiting) {
	RailFacts facts;
	facts.search_screen = true;
	CHECK(rail_action(SectionId::Browse, facts, RailButton::Square) == RailAction::Refresh);
	CHECK(rail_action(SectionId::Browse, facts, RailButton::Triangle) == RailAction::Search);
	CHECK(rail_action(SectionId::Search, facts, RailButton::Square) == RailAction::Refresh);
	CHECK(rail_action(SectionId::Search, facts, RailButton::Triangle) == RailAction::Search);
	facts.search_busy = true;
	const auto hints = rail_shortcuts(SectionId::Search, facts);
	CHECK_EQ(hints.size(), size_t(1));
	CHECK(hints.front().action == RailAction::Search);
	CHECK(rail_action(SectionId::Search, facts, RailButton::Square) == RailAction::None);
	facts.search_screen = false;
	CHECK(rail_shortcuts(SectionId::Search, facts).empty());
}

TEST(a_section_reads_only_its_own_fact) {
	// facts that belong to another section never leak into this one
	CHECK(rail_shortcuts(SectionId::TorBox, finished()).empty());
	CHECK(rail_shortcuts(SectionId::RealDebrid, looking()).empty());
	CHECK(rail_shortcuts(SectionId::Downloads, library_ready()).empty());
	CHECK(rail_shortcuts(SectionId::Downloads, looking()).empty());
	CHECK(rail_shortcuts(SectionId::Install, library_ready()).empty());
	CHECK(rail_shortcuts(SectionId::Install, finished()).empty());
}

TEST(hints_list_exactly_the_available_shortcuts_with_the_contents_words) {
	for (const SectionId id : kProviders) {
		const std::vector<RailShortcut> h = rail_shortcuts(id, library_ready());
		CHECK_EQ(h.size(), static_cast<size_t>(2));
		// Sort before Search, as the library's own hints
		CHECK(h[0].button == RailButton::Square && h[0].action == RailAction::Sort);
		CHECK_EQ(std::string(h[0].label), std::string("Sort"));
		CHECK(h[1].button == RailButton::Triangle && h[1].action == RailAction::Search);
		CHECK_EQ(std::string(h[1].label), std::string("Search"));
	}
	const std::vector<RailShortcut> d = rail_shortcuts(SectionId::Downloads, finished());
	CHECK_EQ(d.size(), static_cast<size_t>(1));
	CHECK(d[0].button == RailButton::Triangle);
	CHECK_EQ(std::string(d[0].label), std::string("Clear finished"));
	const std::vector<RailShortcut> i = rail_shortcuts(SectionId::Install, looking());
	CHECK_EQ(i.size(), static_cast<size_t>(1));
	CHECK(i[0].button == RailButton::Triangle);
	CHECK_EQ(std::string(i[0].label), std::string("Look again"));
}

TEST(every_hint_matches_what_its_button_does) {
	// the hint bar and the press cannot disagree: each hint's button runs the action it names
	const RailFacts all = everything();
	for (int s = 0; s < kSectionCount; s++) {
		const SectionId id = static_cast<SectionId>(s);
		for (const RailShortcut &h : rail_shortcuts(id, all)) {
			CHECK(h.action != RailAction::None);
			CHECK(rail_action(id, all, h.button) == h.action);
			CHECK_EQ(std::string(h.label), std::string(rail_action_label(h.action)));
		}
	}
}

TEST(a_shortcut_that_opens_something_moves_the_focus_and_circle_closes_it) {
	for (const SectionId id : kProviders) {
		for (const RailButton button : {RailButton::Triangle, RailButton::Square}) {
			FakeSection section;
			section.facts = library_ready();
			Zone zone = Zone::Rail;
			CHECK(back(section, zone) == BackAction::None);
			CHECK(press(id, section, zone, button) == RailResult::NeedsFocus);
			CHECK(zone == Zone::Content);
			CHECK_EQ(section.ran.size(), static_cast<size_t>(1));
			// ○ closes what opened, and the pad stays in the content, as for one opened there
			CHECK(back(section, zone) == BackAction::CloseDialog);
			section.dialog = false;
			CHECK(zone == Zone::Content);
			// ○ again goes to the rail, as usual
			CHECK(back(section, zone) == BackAction::FocusRail);
		}
	}
}

TEST(a_shortcut_that_opens_nothing_leaves_the_focus_on_the_rail) {
	FakeSection downloads;
	downloads.facts = finished();
	Zone zone = Zone::Rail;
	CHECK(press(SectionId::Downloads, downloads, zone, RailButton::Triangle) == RailResult::Done);
	CHECK(zone == Zone::Rail);
	CHECK(back(downloads, zone) == BackAction::None);

	FakeSection install;
	install.facts = looking();
	zone = Zone::Rail;
	CHECK(press(SectionId::Install, install, zone, RailButton::Triangle) == RailResult::Done);
	CHECK(zone == Zone::Rail);
	CHECK(back(install, zone) == BackAction::None);
}

TEST(a_confirmation_a_shortcut_opens_takes_the_focus_too) {
	// Clear finished with a question first: the focus moves to the content, and ○ answers "keep them" before it goes to the rail
	FakeSection downloads;
	downloads.facts = finished();
	downloads.asks_before_clearing = true;
	Zone zone = Zone::Rail;
	CHECK(press(SectionId::Downloads, downloads, zone, RailButton::Triangle) == RailResult::NeedsFocus);
	CHECK(zone == Zone::Content);
	CHECK(back(downloads, zone) == BackAction::CloseDialog);
	downloads.dialog = false;
	CHECK(back(downloads, zone) == BackAction::FocusRail);
}

TEST(no_press_acts_where_nothing_is_offered) {
	FakeSection section;   // no facts: signed out, no finished entries, ...
	Zone zone = Zone::Rail;
	for (int s = 0; s < kSectionCount; s++)
		for (const RailButton button : {RailButton::Triangle, RailButton::Square})
			CHECK(press(static_cast<SectionId>(s), section, zone, button) == RailResult::None);
	CHECK(section.ran.empty());
	CHECK(zone == Zone::Rail);
}

TEST(none_and_done_leave_the_pad_where_it_is) {
	CHECK(zone_after_rail_shortcut(RailResult::None) == Zone::Rail);
	CHECK(zone_after_rail_shortcut(RailResult::Done) == Zone::Rail);
	CHECK(zone_after_rail_shortcut(RailResult::NeedsFocus) == Zone::Content);
}

TEST_MAIN()
