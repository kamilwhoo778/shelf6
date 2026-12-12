// What reaches the speaker (Polish P5): the sound cues the screens ask for in one frame are cut down to the one that plays, and
// a cue that was just heard is not heard again too soon. GPU-free and host-tested; kit/sounds.hpp maps the kit's cues onto the
// four kinds here and applies the result to the frame's feedback.
//
//   - One cue per frame. A press that changes two things (a section swap and the focus that follows it) is one sound, the
//     most important one: Error, then Action, then Notice, then Move. The first asked wins a tie.
//   - A failure plays alone: an error never has a success sound on top of it.
//   - A held direction does not machine-gun: the same cue is not heard twice within its kind's gap (Move 70 ms, Action 100 ms,
//     Notice 350 ms, Error 250 ms), measured on the time the gate is stepped with, so tests and the fixed-step preview are exact.
#pragma once

#include <cstdint>
#include <vector>

namespace dm {

// How much a cue matters, and how often it may repeat
enum class CueKind : std::uint8_t {
	Move,     // the highlight moved, a stepper clicked
	Notice,   // a toast arrived
	Action,   // a confirmation, a page change, a dialog, a toggle
	Error,    // refused, failed
};

struct CueRequest {
	int id = 0;   // which cue (the kit's enum value); the gate only compares them
	CueKind kind = CueKind::Action;
};

class CueGate {
public:
	static constexpr float kMoveGap = 0.07f;
	static constexpr float kActionGap = 0.10f;
	static constexpr float kNoticeGap = 0.35f;
	static constexpr float kErrorGap = 0.25f;

	static constexpr float gap_of(CueKind kind) {
		switch (kind) {
		case CueKind::Move: return kMoveGap;
		case CueKind::Notice: return kNoticeGap;
		case CueKind::Action: return kActionGap;
		case CueKind::Error: return kErrorGap;
		}
		return kActionGap;
	}

	// Time moves one frame; call once per frame before pick()
	void advance(float dt) { clock_ += static_cast<double>(dt); }

	// The index of the request that plays this frame, or -1 when none does (nothing asked, or the best one was heard too
	// recently). A request that is not chosen is dropped, not queued.
	int pick(const std::vector<CueRequest> &asked) {
		int best = -1;
		for (size_t i = 0; i < asked.size(); i++)
			if (best < 0 || rank(asked[i].kind) > rank(asked[static_cast<size_t>(best)].kind))
				best = static_cast<int>(i);
		if (best < 0)
			return -1;
		const CueRequest &r = asked[static_cast<size_t>(best)];
		Heard *heard = find(r.id);
		if (heard && clock_ - heard->at < static_cast<double>(gap_of(r.kind)))
			return -1;
		if (!heard) {
			heard_.push_back({r.id, clock_});
		} else {
			heard->at = clock_;
		}
		return best;
	}

private:
	struct Heard {
		int id;
		double at;
	};
	static int rank(CueKind k) { return static_cast<int>(k); }   // Move < Notice < Action < Error
	Heard *find(int id) {
		for (Heard &h : heard_)
			if (h.id == id)
				return &h;
		return nullptr;
	}

	double clock_ = 0.0;
	std::vector<Heard> heard_;
};

} // namespace dm
