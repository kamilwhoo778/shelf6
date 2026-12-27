// Debrid Manager - the rail's sections as they stand today: an empty state for each, behind the Section
// interface (section.hpp). Tasks 6 to 10 swap the real screens in here, one entry at a time (none are left; they are all real now).
#include "section.hpp"

#include <algorithm>
#include <string>

#include "icons.hpp"
#include "browse_section.hpp"
#include "downloads_section.hpp"
#include "install_section.hpp"
#include "library_section.hpp"
#include "search_section.hpp"
#include "settings_section.hpp"
#include "theme.hpp"

namespace dm::ui {

using hui::gfx::Color;
using hui::gfx::Rect;

namespace {

struct Words {
	std::string headline;
	std::string body;
	double bar = -1.0; // 0..1: draw a progress bar of this much; negative: none
};

// What each section says while it has nothing to show. Plain language, one idea per line.
Words empty_words(SectionId id, bool signed_in, const Snapshot &snapshot) {
	if (id == SectionId::Downloads) {
		// Until the real list arrives (Task 7), say what the service says: how many, how fast, how far
		const Progress progress = downloads_progress(snapshot);
		if (progress.active > 0) {
			Words w;
			w.headline = std::to_string(progress.active) + (progress.active == 1 ? " download is running" : " downloads are running");
			w.body = format_speed(snapshot.summary.speed);
			if (progress.known) {
				w.body += ", " + std::to_string(static_cast<int>(progress.fraction * 100.0)) + "% done";
				w.bar = progress.fraction;
			}
			return w;
		}
		if (snapshot.summary.total > 0)
			return {"Nothing is downloading", "Your finished downloads are listed here.", -1.0};
	}
	switch (id) {
	case SectionId::TorBox:
		return signed_in ? Words{"TorBox is signed in", "Your TorBox library will be listed here."}
		                 : Words{"Sign in to TorBox", "Your TorBox library appears here once you sign in."};
	case SectionId::RealDebrid:
		return signed_in ? Words{"Real-Debrid is signed in", "Your Real-Debrid downloads will be listed here."}
		                 : Words{"Sign in to Real-Debrid", "Your Real-Debrid downloads appear here once you sign in."};
	case SectionId::Premiumize:
		return signed_in ? Words{"Premiumize is signed in", "Your Premiumize cloud will be listed here."}
		                 : Words{"Sign in to Premiumize", "Your Premiumize cloud appears here once you sign in."};
	case SectionId::AllDebrid:
		return signed_in ? Words{"AllDebrid is signed in", "Your AllDebrid torrents and saved links will be listed here."}
		                 : Words{"Sign in to AllDebrid", "Your AllDebrid torrents and saved links appear here once you sign in."};
	case SectionId::Browse:
	case SectionId::Search: break;   // the Search screen (search_section.cpp)
	case SectionId::Downloads:
		return {"No downloads yet", "Pick something from a provider and it shows up here with its speed and progress."};
	case SectionId::Install:
		return {"Nothing to install yet", "Finished downloads that can be installed on this console are listed here."};
	case SectionId::Settings: break;   // the Settings screen (settings_section.cpp)
	}
	return {"", ""};
}

class PlaceholderSection final : public Section {
public:
	PlaceholderSection(SectionContext &context, SectionId id) : context_(context), id_(id) {}

	SectionId id() const override { return id_; }
	void update(const SectionFrame &) override {}

	void draw(const SectionDraw &d) const override {
		const Tokens &k = tokens();
		const Words words = empty_words(id_, provider_signed_in(d.snapshot, id_), d.snapshot);
		const float w = 860.0f, h = 400.0f;
		const Rect card{d.area.cx() - w / 2, d.area.cy() - h / 2 - 10.0f, w, h};
		hui::ui::Painter paint(d.list, context_.fonts, context_.theme);
		paint.panel(card);
		// the section's icon in a soft amber disc
		const float icon_y = card.y + 108.0f;
		d.list.circle(card.cx(), icon_y, 58.0f, k.accent.with_alpha(0.12f));
		d.list.ring(card.cx(), icon_y, 58.0f, 2.0f, k.accent.with_alpha(0.45f));
		draw_section_icon(d.list, context_.fonts, id_, card.cx(), icon_y, 58.0f, k.accent);
		hui::ui::text(d.list, context_.fonts.display, words.headline, card.cx(), card.y + 232.0f, 44.0f, k.text, hui::gfx::Align::center);
		if (words.bar >= 0.0) {
			// the aggregate progress: a track, the amber fill, then the speed and how far
			const Rect track{card.cx() - 280.0f, card.y + 268.0f, 560.0f, 14.0f};
			d.list.rounded_rect(track, 7.0f, k.line);
			d.list.rounded_rect({track.x, track.y, std::max(14.0f, track.w * static_cast<float>(words.bar)), track.h}, 7.0f, k.accent);
			hui::ui::text(d.list, context_.fonts.regular, words.body, card.cx(), card.y + 332.0f, 28.0f, k.muted, hui::gfx::Align::center);
		} else {
			hui::ui::paragraph(d.list, context_.fonts.regular, words.body, card.cx(), card.y + 288.0f, 28.0f, w - 140.0f, 40.0f, k.muted, 3,
			                   hui::gfx::Align::center);
		}
	}

private:
	SectionContext &context_;
	SectionId id_;
};

} // namespace

std::vector<std::unique_ptr<Section>> make_sections(SectionContext &context) {
	std::vector<std::unique_ptr<Section>> sections;
	// debrid-manager: Task 6. The providers are the library screens; they share one hub, so what one
	// loaded (and a search over All providers) is there for the others
	std::shared_ptr<LibraryShared> library = std::make_shared<LibraryShared>(context.results, context.toasts, context.prefs);
	for (int i = 0; i < kSectionCount; i++) {
		const SectionId id = static_cast<SectionId>(i);
		if (is_provider(id))
			sections.push_back(make_library_section(context, id, library));
		else if (id == SectionId::Search)
			sections.push_back(make_search_section(context, library));
		else if (id == SectionId::Browse)
			sections.push_back(make_browse_section(context, library));
		else if (id == SectionId::Downloads)
			sections.push_back(make_downloads_section(context));   // debrid-manager: Task 7
		else if (id == SectionId::Install)
			sections.push_back(make_install_section(context));     // debrid-manager: Task 10
		else if (id == SectionId::Settings)
			sections.push_back(make_settings_section(context));    // debrid-manager: Task 8
		else
			sections.push_back(std::make_unique<PlaceholderSection>(context, id));
	}
	return sections;
}

} // namespace dm::ui
