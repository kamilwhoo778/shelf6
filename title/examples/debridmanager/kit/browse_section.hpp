#pragma once

#include "library_section.hpp"

namespace dm::ui {
std::unique_ptr<Section> make_browse_section(SectionContext &context, std::shared_ptr<LibraryShared> library);
}
