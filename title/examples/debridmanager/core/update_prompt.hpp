// The question the app asks at the start when a newer version is out: "Update now" or "Not now". This is its logic, with no GPU and
// no kit: when it opens, which button has the pad, and what a press means. kit/app.cpp steps it once a frame and draws it.
//
//  * only the check made at the start brings it up, and only once in a run: a check the user makes later, in Settings, already
//    shows its answer on the card there
//  * it waits until nothing else is open (the startup screen, What's new, a sign-in, the menu)
//  * it opens by itself, so for a moment it takes no answer: a press meant for the screen behind must not start an update
//
// title/tests/test_title_update.cpp tests it.
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "question.hpp"
#include "title_update.hpp"

namespace dm {

class UpdatePrompt {
public:
	enum class Event { None, Opened, Moved, Update, Later };
	struct Pad {
		bool confirm = false, back = false, left = false, right = false;
	};
	static constexpr float kDeafSeconds = 0.4f;

	// The check at the start was sent
	void begin() {
		if (step_ == Step::Idle)
			step_ = Step::Waiting;
	}
	// Once a frame. `free`: nothing else is open, so the question may open now
	Event step(const TitleUpdateState &state, bool free, const Pad &pad, float dt) {
		if (step_ == Step::Waiting) {
			if (state.phase == TitleUpdatePhase::Checking)
				return Event::None;
			if (state.phase != TitleUpdatePhase::Available || !state.can_install()) {
				step_ = Step::Over;
				return Event::None;
			}
			if (!free)
				return Event::None;
			step_ = Step::Open;
			open_for_ = 0.0f;
			focus_.opened(false);
			return Event::Opened;
		}
		if (step_ != Step::Open)
			return Event::None;
		open_for_ += dt;
		if (open_for_ < kDeafSeconds)
			return Event::None;
		if (pad.back)
			return answer(Event::Later);
		if (pad.confirm)
			return answer(focus_.on_yes() ? Event::Update : Event::Later);
		const int before = focus_.index();
		if (pad.left || pad.right)
			focus_.move_to(pad.left ? 0 : 1);
		return focus_.index() != before ? Event::Moved : Event::None;
	}
	// The service went away while it was open: there is nothing to answer any more
	void dismiss() {
		if (step_ == Step::Open)
			step_ = Step::Over;
	}

	bool open() const { return step_ == Step::Open; }
	int focus() const { return focus_.index(); }   // 0 Update now, 1 Not now

private:
	enum class Step { Idle, Waiting, Open, Over };

	Event answer(Event event) {
		step_ = Step::Over;
		return event;
	}

	Step step_ = Step::Idle;
	QuestionFocus focus_;
	float open_for_ = 0.0f;
};

} // namespace dm
