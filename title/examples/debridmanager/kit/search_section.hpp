// Debrid Manager - the live search screen, behind the Section interface.
//
//   header     title and status line on the left, Search (Triangle) and Refresh (Square) pills on the right
//   chips      provider chips (signed-in accounts only), quick filter chips (PS4 PS5 FPKG PKG PPSA) and Cached only
//   grid       two columns of hit cards; Confirm adds/downloads/installs through POST search/add, Triangle shows details
//   details    TextViewer with the hit's title, hash, size, seeders, date and details URL
//   search     the kit's on-screen keyboard along the bottom
#pragma once

#include "section.hpp"

#include <memory>

namespace dm::ui {

std::unique_ptr<Section> make_search_section(SectionContext &context);

} // namespace dm::ui
