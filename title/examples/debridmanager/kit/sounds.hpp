// The title's sound policy (Polish P5): which of the kit's cues is a move, a notice, an action or an error, and the pass that cuts
// one frame's requests down to the one cue that plays (core/cue_gate.hpp). The screens keep asking for the cue that fits what the
// user did; this decides what is heard.
#pragma once

#include "../core/cue_gate.hpp"
#include "../core/shell_model.hpp"

#include "ui/feedback.hpp"

#include <vector>

namespace dm::ui {

inline CueKind cue_kind(hui::audio::Cue cue) {
	using hui::audio::Cue;
	switch (cue) {
	case Cue::focus:
	case Cue::tick:
	case Cue::slider:
		return CueKind::Move;
	case Cue::notify:
	case Cue::saved:
		return CueKind::Notice;
	case Cue::error:
	case Cue::invalid:
		return CueKind::Error;
	default:
		return CueKind::Action;
	}
}

// What a toast sounds like: failures and warnings are errors (a warning softer and higher), a success is the soft "saved" chime,
// anything else the notification. The shell plays it for every toast that appears, wherever it was pushed from.
inline hui::audio::CueEvent toast_cue(ToastKind kind) {
	using hui::audio::Cue;
	hui::audio::CueEvent e;
	switch (kind) {
	case ToastKind::Error: e.cue = Cue::error; break;
	case ToastKind::Warning:
		e.cue = Cue::error;
		e.pitch = 1.12f;
		e.gain = 0.7f;
		break;
	case ToastKind::Success: e.cue = Cue::saved; break;
	case ToastKind::Info: e.cue = Cue::notify; break;
	}
	return e;
}

// A switch flipped: the same cue, a step higher when it turned on and a step lower when it turned off
inline void toggle_cue(hui::ui::Feedback &fb, bool on) {
	fb.play(hui::audio::Cue::toggle, on ? 1.0f : 0.84f);
}

// Cuts the frame's requests to the one that plays (or none), in place. Call once per frame with that frame's dt, after the screens
// have asked and before the platform plays them.
inline void gate_cues(CueGate &gate, hui::ui::Feedback &feedback, float dt) {
	gate.advance(dt);
	std::vector<CueRequest> asked;
	asked.reserve(feedback.cues.size());
	for (const hui::audio::CueEvent &e : feedback.cues)
		asked.push_back({static_cast<int>(e.cue), cue_kind(e.cue)});
	const int chosen = gate.pick(asked);
	if (chosen < 0) {
		feedback.cues.clear();
		return;
	}
	const hui::audio::CueEvent keep = feedback.cues[static_cast<size_t>(chosen)];
	feedback.cues.clear();
	feedback.cues.push_back(keep);
}

} // namespace dm::ui
