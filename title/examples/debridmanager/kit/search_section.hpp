// Debrid Manager - the live search screen, behind the Section interface.
//
//   header     title and status line on the left, Search (Triangle) and Refresh (Square) pills on the right
//   chips      provider chips (signed-in accounts only), quick filter chips (PS4 PS5 FPKG PKG PPSA) and Cached only
//   grid       two columns of hit cards; Confirm adds a result to the cloud (POST search/add) and, when the service already
//              has it, opens its files in the library's own panel (item_panel.hpp); Triangle shows details
//   details    TextViewer with the hit's title, hash, size, seeders, date and details URL
//   search     the kit's on-screen keyboard along the bottom
#pragma once

#include "library_section.hpp"
#include "section.hpp"

#include <memory>

namespace dm::ui {

std::unique_ptr<Section> make_search_section(SectionContext &context, std::shared_ptr<LibraryShared> library);

} // namespace dm::ui
