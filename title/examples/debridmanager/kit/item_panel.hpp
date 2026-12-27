// Debrid Manager - the panel of one library item: its files with Download all, As one ZIP, Install all and Install or Download for each
// file, the question before anything starts, the folder picker of that question, and the question of where the rest goes when a queue does
// not fit. The library screens open it on a card and Search on a result it added, so an item is the same wherever it is opened.
//
// The owner calls, once a frame and in this order: input(), its own input when that says the pad was not the panel's, animate(); draw() after
// everything it draws itself; and it hands its hints(), back() and dialog_open() to the panel while the panel is there.
#pragma once

#include "../core/library_hub.hpp"
#include "folder_picker.hpp"
#include "section.hpp"
#include "space_dialog.hpp"
#include "ui/components/skeleton.hpp"

#include <span>
#include <string>
#include <vector>

namespace dm::ui {

// What a card and the panel say under a name: the size, the files, the date
std::string item_meta(const LibraryHub &hub, const lib::Entry &e);
// A small label; its width
float item_chip(hui::gfx::DrawList &list, const hui::ui::Fonts &fonts, float x, float cy, const std::string &text, hui::gfx::Color fg);

class ItemPanel {
public:
	ItemPanel(SectionContext &context, LibraryHub &hub, bool alongside_metadata = false);

	// Opens on an entry the hub holds; it follows that entry and closes when it is gone (a sign-out)
	void open(const lib::Entry &e);
	// The owner leaves the screen: all of it goes at once. Packages that are being added go on, and the question of where the rest goes
	// stays with the hub.
	void close();
	// The pad is the panel's, or one of its questions'
	bool is_open() const { return picker_.is_open() || space_.is_open() || confirm_open_ || details_open_; }
	// Open, or still fading
	bool visible() const {
		return is_open() || details_amount_ > 0.02f || confirm_amount_ > 0.02f || picker_.visible() || space_.visible() || space_picking_;
	}
	// ○: closes what is on top. False when nothing of it was open.
	bool back();

	// True when the pad was the panel's in this frame: the owner leaves it alone
	bool input(const SectionFrame &f);
	void animate(const SectionFrame &f);
	void draw(const SectionDraw &d) const;
	// How far what lies beneath fades back for the folder picker's glass (0..1)
	float under() const { return picker_.shown(); }
	std::span<const hui::ui::Hint> hints() const { return hints_; }

private:
	using Act = lib::ActSpec;   // one button of the panel
	using Rect = hui::gfx::Rect;

	// One row of the file list
	struct Row {
		std::string label;
		int64_t size = lib::kUnknown;
		bool image = false;
		bool pkg = false;
		bool link = false;  // a Real-Debrid link without a file name
	};
	struct PanelGeometry {
		Rect panel;
		std::vector<std::string> title;
		float meta_baseline = 0;
		float actions_y = 0;
		float label_y = 0;   // the baseline of "Files"
		Rect files;          // the viewport of the file list
	};

	LibraryHub &hub() const { return hub_; }
	PanelGeometry panel_geometry(const lib::Entry &e) const;
	Rect action_rect(const PanelGeometry &g, size_t i, const std::vector<Act> &acts) const;
	float action_width(const Act &a) const;
	const lib::Entry *details_entry() const;
	std::vector<Row> rows_for(const lib::Entry &e, const lib::Inventory &inv) const;
	lib::Plan plan_for(const lib::Entry &e, const lib::Inventory &inv, Act::What what) const;
	void ask(const lib::Plan &plan, hui::ui::Feedback &fb, lib::Plan instead = {});
	void close_confirm();
	bool installing() const { return plan_.kind == lib::Plan::Kind::Install; }
	void follow_install();
	void choose_destination();
	void input_details(const SectionFrame &f);
	void input_confirm(const SectionFrame &f);
	void ask_image(lib::Plan plan, hui::ui::Feedback &fb);
	void refresh_image_drives();
	void input_image(const SectionFrame &f);
	void draw_image(const SectionDraw &d) const;
	bool image_fits() const;
	void build_hints();
	void draw_details(const SectionDraw &d) const;
	void draw_confirm(const SectionDraw &d) const;

	SectionContext &context_;
	LibraryHub &hub_;
	bool alongside_metadata_;
	std::string free_text_;
	std::vector<hui::ui::Hint> hints_;

	// the details panel
	bool details_open_ = false;
	Presence details_amount_;
	std::string details_key_;
	lib::Inventory inv_;
	float inv_age_ = 0.0f;
	int action_ = 0;
	int file_ = -1;   // -1: the buttons; else the file row
	hui::ui::Scroller file_scroll_;
	hui::ui::Skeleton files_skeleton_;

	// the confirmation
	bool confirm_open_ = false;
	bool image_mode_ = false, submitting_image_ = false;
	unsigned image_generation_ = 0;
	inst::Destinations drives_;
	int drive_ = -1;
	float drive_age_ = 0;
	bool drives_pending_ = false;
	Presence confirm_amount_;
	lib::Plan plan_;
	lib::Plan instead_;           // Install: the download of the same files
	int confirm_focus_ = 0;
	struct InstallView {
		std::string status;               // what it is doing, empty while the player is asked
		std::vector<std::string> notes;   // what to know before saying yes, or why it cannot be done
		const char *yes = "Install", *no = "Cancel";
		bool can = false;                 // the yes button works
		bool bad = false;                 // the notes say why it stopped
		bool nothing = false;             // none of the packages can be installed
		bool asks = false;                // yes answers a question
	} install_view_;
	std::string chosen_folder_;   // debrid-manager: Task 8: where this download goes, when the picker chose; empty: the default

	FolderPicker picker_;   // debrid-manager: Task 8
	// debrid-manager: smart space. A queue that did not fit asks where the rest goes (the hub keeps the question, space_offer()): this
	// dialog shows it, and "Choose a folder..." opens the folder picker above it.
	SpaceDialog space_;
	bool space_picking_ = false;   // the folder picker is for the question
};

} // namespace dm::ui
