// Debrid Manager - the Install screen, behind the Section interface.
//
// What it lists and says comes from the service (GET installs, src/smp.c) through core/installs.hpp; the pictures through
// core/image_cache.hpp. This file draws and takes the pad:
//
//   the grid       two columns of cards: the item's icon0, its title, what it is (base game, patch, DLC, folder, image), its
//                  version and size, and how it stands (ready, waiting, installing with the amber filament, installed, failed
//                  with the service's own sentence, "Installed and cleaned up", "Installed, files kept: ...")
//   the banner     ShadowMountPlus is missing or too old for something: what still works and what does not
//   the queue      while something installs: the current one with its filament, how many wait, and Cancel
//   ✕ on a card    the details panel: the game's art (pic1, else pic0) dimmed full-bleed behind a glass panel, or the app's
//                  landscape when it has none. Install (a package) or Add to library (a game folder or image, which asks for
//                  the drive first), Retry after a failure, Cancel while it is queued or running
//   □              the same action, without opening the panel
//   △              look for things to install again
//   the guards     a refusal that wants a word (installed already, an older version) asks first and sends again with
//                  confirm; a patch without its base offers "Install the base game first"; any other refusal is a toast in
//                  the service's own sentence
//
// A finished download's Install button (Downloads) opens this screen on that download's items.
#pragma once

#include "section.hpp"

#include <memory>

namespace dm::ui {

std::unique_ptr<Section> make_install_section(SectionContext &context);

} // namespace dm::ui
