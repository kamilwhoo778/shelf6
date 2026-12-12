// Debrid Manager - the folder picker (debrid-manager: Task 8). A glass dialog that browses the console's storage through the
// service (core/folder_browser.hpp: GET dirs, POST mkdir) and says which folder was chosen. One class serves every place that
// asks for a folder: the library's download confirmation, Downloads' Move, and Settings > Downloads.
//
//   drives      a chip for each: Internal storage, USB 0 ... (the first row, ← → and ✕)
//   path        the breadcrumbs of the folder being looked at; ✕ on one goes there
//   list        "Up one level", then the sub folders (✕ opens one); files are listed dimmed, to say what is in the folder
//   △           choose this folder (the one on screen)
//   □           New folder: the kit's on-screen keyboard names it, the service makes it, and the picker goes in
//   ○           close the keyboard, else cancel
//
// The owner calls open(), then update() and draw() every frame (the picker animates out after it closes), forwards ○ to
// back(), and reads the answer with take_chosen().
#pragma once

#include "../core/focus_depth.hpp"
#include "../core/folder_browser.hpp"
#include "section.hpp"
#include "ui/components/keyboard.hpp"
#include "ui/motion.hpp"

#include <span>
#include <string>
#include <vector>

namespace dm::ui {

class FolderPicker {
public:
	explicit FolderPicker(SectionContext &context);

	// Opens at `start` (a folder that may be gone: the nearest one above it that exists is used). `heading` is the title.
	void open(const std::string &start, const std::string &heading = "Choose a folder");
	bool is_open() const { return open_; }
	// Open, or still sliding away: the owner keeps drawing it
	bool visible() const { return open_ || amount_ > 0.02f; }
	float shown() const { return amount_; }   // 0..1, for the section beneath to fade back while the glass is up
	// The folder that was chosen, once
	bool take_chosen(std::string &out);

	// ○ while the picker is open: closes the keyboard first, else the picker. Always returns true.
	bool back();

	void update(const SectionFrame &frame);
	void draw(const SectionDraw &draw) const;
	std::span<const hui::ui::Hint> hints() const { return hints_; }

private:
	enum class Zone { Drives, Path, List };
	struct Row {
		enum class Kind { Up, Folder, File } kind = Kind::Folder;
		std::string name;
		int64_t size = 0;
	};
	struct CrumbBox {
		Crumb crumb;
		hui::gfx::Rect rect;
	};

	static hui::gfx::Rect panel_rect();
	static hui::gfx::Rect list_rect();
	static hui::gfx::Rect naming_rect();
	static constexpr float kRowH = 64.0f, kRowGap = 8.0f;

	void rebuild_rows();
	std::vector<CrumbBox> crumb_boxes(bool *cut = nullptr) const;
	int focusable_rows() const;
	int row_count() const { return static_cast<int>(rows_.size()); }
	bool row_focusable(int i) const { return i >= 0 && i < row_count() && rows_[static_cast<size_t>(i)].kind != Row::Kind::File; }
	float row_top(int i) const { return static_cast<float>(i) * (kRowH + kRowGap); }
	void close();
	void start_naming(hui::ui::Feedback &fb);
	void input_main(const SectionFrame &f);
	void input_naming(const SectionFrame &f);
	void build_hints();
	void draw_row(hui::gfx::DrawList &list, const Row &row, int index, const hui::gfx::Rect &r) const;
	void draw_naming(const SectionDraw &d) const;

	SectionContext &context_;
	FolderBrowser browser_;
	std::string heading_;
	bool open_ = false;
	float amount_ = 0.0f;
	float naming_amount_ = 0.0f;

	Zone zone_ = Zone::List;
	int drive_ = 0;
	int crumb_ = 0;
	int row_ = 0;
	uint32_t seen_version_ = 0;
	std::vector<Row> rows_;
	std::string came_from_;     // the folder just left by "Up": focus returns to it
	std::string entered_from_;  // the path before the last change
	FocusDepth depth_;
	hui::ui::Scroller scroll_;

	bool naming_ = false;
	std::string name_;
	hui::ui::Keyboard keys_;

	std::string chosen_;
	bool chosen_ready_ = false;
	std::vector<hui::ui::Hint> hints_;
};

} // namespace dm::ui
