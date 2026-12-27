// Debrid Manager - the Settings screen (debrid-manager: Task 8), behind the Section interface.
//
// A strip of five pages along the top and the page's grouped rows under it, in the shell's style (cards that lift on focus,
// toggles and steppers in Graphite + Amber). What each page does matches the 1.x web UI's settings, through core/:
//
//   Accounts       each provider's name, plan and expiry; ✕ signs in (the QR card, core/signin.hpp) or signs out (asks first)
//   Downloads      the download folder (the folder picker), unpack, delete archives, auto-remove, files at a time, connections
//                  per file, date format: each change goes to the service as the 1.x web UI sent it (core/download_settings.hpp)
//   Display        Reduce motion, kept in the title's own save data
//   Service and updates   the app's own update, behind core/title_update.hpp's TitleUpdater; then the service's version, port and
//                  uptime (the app carries the service, so it has no update of its own)
//   About          version, What's new (release-notes.txt) and Licences (the staged notices)
//
// ← → on the strip change the page, ↓ goes into it, ↑ comes back. ← on a row asks for the rail (a stepper takes ← → itself);
// ○ closes a dialog first, then hands the focus back to the rail.
#pragma once

#include "section.hpp"

#include <memory>

namespace dm::ui {

std::unique_ptr<Section> make_settings_section(SectionContext &context);

} // namespace dm::ui
