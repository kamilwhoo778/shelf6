// Debrid Manager - the "Not enough space" question. A glass dialog that says what is needed and what is free, and lists the other drives
// that would hold it (the roomiest first, already chosen), then "Choose a folder..." (the folder picker) and Cancel. When no drive
// holds it, it says how far off the roomiest one is and offers only the folder picker and Cancel. Both screens that stop a
// download for lack of room use it: a library queueing a selection (core/library_hub.hpp keeps the question) and Downloads' "Choose
// another drive" on a download that stopped (core/downloads.hpp).
//
// The owner calls open() with the offer (core/space_offer.hpp), then update() and draw() every frame (the dialog animates out
// after it closes), forwards ○ to back(), and reads the answer once with take_answer(). It does not act on the answer.
#pragma once

#include "../core/motion.hpp"
#include "../core/space_offer.hpp"
#include "section.hpp"
#include "ui/motion.hpp"

#include <span>
#include <string>
#include <vector>

namespace dm::ui {

class SpaceDialog {
public:
	explicit SpaceDialog(SectionContext &context) : context_(context) {}

	struct Answer {
		enum class Kind { None, Drive, Folder, Cancel } kind = Kind::None;
		size_t index = 0;   // Drive: the choice (offer().choices[index])
	};

	// `subject` is what the question is about: the name of the download or of the selection
	void open(const SpaceOffer &offer, const std::string &subject);
	bool is_open() const { return open_; }
	// Open, or still sliding away: the owner keeps drawing it
	bool visible() const { return open_ || amount_ > 0.02f; }
	// Hides it without an answer (the owner leaves the screen; the question is still open where it is kept)
	void close() { open_ = false; }
	const SpaceOffer &offer() const { return offer_; }

	// ○ while it is open: Cancel. Always returns true.
	bool back();
	// The answer, once
	Answer take_answer();

	void update(const SectionFrame &frame);
	void draw(const SectionDraw &draw) const;
	std::span<const hui::ui::Hint> hints() const { return hints_; }

private:
	size_t rows() const { return offer_.choices.size() + 2; }   // the drives, "Choose a folder...", Cancel
	hui::gfx::Rect panel() const;
	hui::gfx::Rect row(size_t i) const;
	std::string row_label(size_t i) const;
	void answer(Answer::Kind kind, size_t index);

	SectionContext &context_;
	SpaceOffer offer_;
	std::string subject_;
	std::vector<std::string> body_lines_, none_lines_;
	float height_ = 0.0f, rows_top_ = 0.0f;

	bool open_ = false;
	Presence amount_;
	size_t focus_ = 0;
	hui::ui::SpringRect pill_;
	Answer answer_;
	std::vector<hui::ui::Hint> hints_;
};

} // namespace dm::ui
