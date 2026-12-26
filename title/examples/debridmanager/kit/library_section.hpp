// Debrid Manager - the provider library screens (TorBox, Real-Debrid, Premiumize, AllDebrid), behind the Section interface.
//
// One section class serves every provider. What it shows and does matches the 1.x web UI
// through core/library.hpp and core/library_hub.hpp; this file only draws and takes the pad:
//
//   the grid       two columns of entry cards that lift on focus (focus depth), a status line, the sort and
//                  search pills, one line per failed source, skeleton cards while loading, empty and
//                  error states. The whole cloud loads by itself, page after page (core/library_hub.hpp): a
//                  footer says "Loading your library... N so far" while pages come, and search and filters
//                  take in each page as it arrives. Only the rows on screen are laid out and drawn.
//   L2 / R2        a screenful of rows up or down (held: faster); a held up or down speeds up after 0.4 s
//   ✕ on a card    the details panel slides in from the right: the files, Download all (or Download),
//                  As one ZIP (TorBox), and per file ✕ Download / △ Install (.pkg files the service installs)
//   Download       a confirmation names the destination (the service's default folder) before anything is queued;
//                  progress and results come back as toasts
//   △              search: the kit's on-screen keyboard, scope This provider / All providers
//   □              sort (name, size, date, both directions)
//   OPTIONS        Go to top, Refresh library (the shell's menu lists the section's own entries first)
//   refreshing     a loaded library keeps itself current while it is on screen (core/library_hub.hpp keep_fresh): new entries come in on
//                  top, a short toast says how many, "Updated 3 min ago" sits under the status line, and the card the pad is on, the
//                  scroll position, the details panel, the search and the sort are not disturbed
//   signed out     a sign-in card; ✕ opens Settings > Accounts for the provider (Navigation::open_accounts)
#pragma once

#include "../core/library_hub.hpp"
#include "section.hpp"

#include <memory>
#include <string>

namespace dm::ui {

// What the three provider sections share: the hub (loaded data survives switching sections, and an All providers
// search sees every provider), and the sort order and search text, one setting for all of them as on the web page
struct LibraryShared {
	LibraryHub hub;
	lib::Sort sort = lib::Sort::DateDesc;
	lib::QuickSet quick;  // the PS4 / PS5 / FPKG / PKG / PPSA filters that are on
	std::string query;
	bool all = false;  // the search scope: All providers (the default is the provider being shown)

	// debrid-manager: Task 8. The title's preferences hold the sort order and the quick filters of the last run; the sections write
	// them back as they change
	Preferences &prefs;

	LibraryShared(ResultRouter &router, ToastQueue &toasts, Preferences &preferences)
	    : hub(router, toasts), sort(preferences.sort), quick(preferences.quick), prefs(preferences) {}
};

std::unique_ptr<Section> make_library_section(SectionContext &context, SectionId id, std::shared_ptr<LibraryShared> shared);

} // namespace dm::ui
