// What a screen needs to ask a question that cannot be undone (deleting downloaded files), with no GPU and no kit:
//
//  * the focus of its two buttons: whenever a question opens, or another one takes its place, the safe button has it, so a press
//    that was meant for the question that was there cannot answer the one that came
//  * the gate for the question that first has to ask the service what it would delete: while that is out, nothing else is asked
//    on the screen, and its answer does not open over a question that is open already
//
// Used by the Install screen (core/installs.hpp) and the Downloads screen (kit/downloads_section.cpp);
// title/tests/test_installs.cpp tests it.
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace dm {

// Which button of the open question has the pad: 0 is the yes button (on the left), 1 the no button
class QuestionFocus {
public:
	int index() const { return index_; }
	bool on_yes() const { return index_ == 0; }
	// A question opens or another takes its place. no_first: the no button is the safe one (almost always; a question whose
	// refusal is the yes button starts on that one)
	void opened(bool no_first = true) { index_ = no_first ? 1 : 0; }
	// The pad moves it (left is yes, right is no)
	void move_to(int index) { index_ = index <= 0 ? 0 : 1; }

private:
	int index_ = 1;
};

// The question that asks the service what a deletion would take is out
class QuestionGate {
public:
	// false: it is out already, so the new one is not asked
	bool begin_preview() {
		if (previewing_)
			return false;
		previewing_ = true;
		waited_ = 0.0f;
		told_ = false;
		return true;
	}
	void end_preview() { previewing_ = false; }
	// Time passes (seconds). True once, when the answer has taken longer than a moment: the screen says it is checking (a large folder
	// on a USB drive takes a while; an answer that comes at once needs no word)
	bool slow(float dt) {
		if (!previewing_ || told_)
			return false;
		waited_ += dt;
		if (waited_ < kSlowAfter)
			return false;
		told_ = true;
		return true;
	}
	static constexpr float kSlowAfter = 1.5f;
	bool previewing() const { return previewing_; }
	// May a question open now? Not while the service is measuring what the last one would delete
	bool may_open() const { return !previewing_; }
	// The answer to the preview came: its question opens only when no other one is open
	static bool may_show(bool another_open) { return !another_open; }

private:
	bool previewing_ = false;
	bool told_ = false;
	float waited_ = 0.0f;
};

} // namespace dm
