// Debrid Manager - a scrollable text panel (debrid-manager: Task 8), for What's new and Licences on the About page. It takes
// lines of text (core/text_doc.hpp), wraps them to the panel, and scrolls with the D-pad, the right stick and L2 / R2 (a
// page). "- " starts a bullet; a line "== Name ==" is a heading. Text is 24 px or more.
#pragma once

#include "section.hpp"
#include "ui/motion.hpp"

#include <span>
#include <string>
#include <vector>

namespace dm::ui {

class TextViewer {
public:
	explicit TextViewer(SectionContext &context) : context_(context) {}

	// `size` is the text size (24 or more)
	void open(const std::string &title, const std::vector<std::string> &lines, float size = 26.0f);
	void close() { open_ = false; }
	bool is_open() const { return open_; }
	bool visible() const { return open_ || amount_ > 0.02f; }
	float shown() const { return amount_; }   // 0..1, for the section beneath to fade back while the glass is up
	bool back() {
		close();
		return true;
	}

	void update(const SectionFrame &frame);
	void draw(const SectionDraw &draw) const;
	std::span<const hui::ui::Hint> hints() const { return hints_; }

private:
	struct Line {
		enum class Kind { Text, Bullet, Heading, Gap } kind = Kind::Text;
		std::string text;
		bool first = true;   // the first line of a bullet carries the dot
	};
	static hui::gfx::Rect panel_rect();
	static hui::gfx::Rect text_rect();
	float line_height() const { return size_ * 1.45f; }
	float content_height() const;
	float max_scroll() const;

	SectionContext &context_;
	bool open_ = false;
	float amount_ = 0.0f;
	std::string title_;
	std::vector<Line> lines_;
	float size_ = 26.0f;
	hui::ui::Scroller scroll_;
	std::vector<hui::ui::Hint> hints_;
};

} // namespace dm::ui
