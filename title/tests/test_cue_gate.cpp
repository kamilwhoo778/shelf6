// The sound cues that reach the speaker (core/cue_gate.hpp): one per frame, the most important, and no machine-gun.
#include "check.hpp"
#include "cue_gate.hpp"

using namespace dm;

namespace {
constexpr float kDt = 1.0f / 60.0f;
constexpr int kFocus = 1, kSelect = 2, kError = 3, kNotify = 4, kTab = 5;

CueRequest focus() { return {kFocus, CueKind::Move}; }
CueRequest select() { return {kSelect, CueKind::Action}; }
CueRequest tab() { return {kTab, CueKind::Action}; }
CueRequest error() { return {kError, CueKind::Error}; }
CueRequest notify() { return {kNotify, CueKind::Notice}; }
} // namespace

TEST(nothing_asked_plays_nothing) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({}) == -1);
}

TEST(one_cue_plays_one_frame) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({select()}) == 0);
}

TEST(two_cues_in_a_frame_play_the_more_important_one_only) {
	CueGate gate;
	gate.advance(kDt);
	// a section swap's tab and the focus that follows it: the tab is heard
	CHECK(gate.pick({focus(), tab()}) == 1);
	gate.advance(1.0f);
	// a toast on top of a press: the press is heard
	CHECK(gate.pick({notify(), select()}) == 1);
	gate.advance(1.0f);
	// a toast on top of a focus move: the toast is heard
	CHECK(gate.pick({focus(), notify()}) == 1);
}

TEST(a_failure_plays_alone_and_never_with_a_success_sound) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({select(), notify(), error(), focus()}) == 2);
	gate.advance(1.0f);
	CHECK(gate.pick({error(), select()}) == 0);
}

TEST(the_same_cue_twice_in_a_frame_is_one_sound) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({select(), select()}) == 0);   // one index comes back: the caller plays only that one
}

TEST(the_first_asked_wins_a_tie) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({select(), tab()}) == 0);
}

TEST(a_held_direction_is_rate_limited) {
	CueGate gate;
	int heard = 0;
	// 60 fps, the focus asks every frame for one second
	for (int i = 0; i < 60; i++) {
		gate.advance(kDt);
		if (gate.pick({focus()}) >= 0)
			heard++;
	}
	CHECK(heard >= 12);   // about every 70 ms: still a clear ticking
	CHECK(heard <= 15);
}

TEST(a_held_direction_at_the_pads_own_repeat_is_not_thinned_out) {
	CueGate gate;
	int heard = 0, asked = 0;
	// a repeat every 100 ms, as a held stick gives
	for (int i = 0; i < 120; i++) {
		gate.advance(kDt);
		std::vector<CueRequest> req;
		if (i % 6 == 0) {
			req.push_back(focus());
			asked++;
		}
		if (gate.pick(req) >= 0)
			heard++;
	}
	CHECK(heard == asked);
}

TEST(errors_repeat_no_faster_than_a_quarter_second) {
	CueGate gate;
	int heard = 0;
	for (int i = 0; i < 60; i++) {
		gate.advance(kDt);
		if (gate.pick({error()}) >= 0)
			heard++;
	}
	CHECK(heard >= 4);
	CHECK(heard <= 5);
}

TEST(a_toast_cue_is_not_repeated_by_a_burst_of_toasts) {
	CueGate gate;
	int heard = 0;
	for (int i = 0; i < 12; i++) {   // 0.2 s of toasts
		gate.advance(kDt);
		if (gate.pick({notify()}) >= 0)
			heard++;
	}
	CHECK(heard == 1);
}

TEST(a_cue_that_was_cut_does_not_hold_the_next_one_back) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({select()}) == 0);
	gate.advance(0.03f);
	CHECK(gate.pick({select()}) == -1);   // too soon: dropped, and it does not restart the gap
	gate.advance(0.08f);
	CHECK(gate.pick({select()}) == 0);    // 0.11 s after the one that played
}

TEST(different_cues_do_not_limit_each_other) {
	CueGate gate;
	gate.advance(kDt);
	CHECK(gate.pick({select()}) == 0);
	gate.advance(kDt);
	CHECK(gate.pick({tab()}) == 0);
}

TEST_MAIN()
