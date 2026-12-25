// Debrid Manager - the Downloads screen, behind the Section interface.
//
// What it shows and does matches the 1.x web UI (its job polling, model, buttons, list and password prompt)
// through core/downloads.hpp; the transfers themselves are tracked by the shell's DownloadsMonitor
// (core/downloads_monitor.hpp), so the history and the toasts keep running while another section is open.
//
//   header      "2 active, 1 queued" and the combined speed, the Active and Needs attention filters, Clear finished
//   the list    one card per job (the Stream Installs are on the Install screen), in the web page's order: name, state, the amber filament
//               (kit/filament.cpp), size and pace, and the error or note under it
//   the panel   the focused transfer: speed and time left, its 60 second speed sparkline, where it goes, the note
//   ✕ on a card does the card's main action (Pause, Resume or Retry, Enter password, Remove from list, Stop)
//   □           every action of the card in a menu; Cancel and Stop ask first, in the web page's words
//   △           Clear finished
//   password    the on-screen keyboard, when a job needs one (asked once by itself, as the web page does)
//
// Move (Choose another folder) opens the folder picker (folder_picker.hpp).
#pragma once

#include "section.hpp"

#include <memory>

namespace dm::ui {

std::unique_ptr<Section> make_downloads_section(SectionContext &context);

} // namespace dm::ui
