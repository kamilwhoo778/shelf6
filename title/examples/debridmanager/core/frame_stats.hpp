// The frame-time readout (Polish P6): the average and the worst frame over the last 2 seconds, whether any frame missed 16.7 ms,
// and the log line written every 10 seconds while the readout is on. GPU-free and host-tested; the overlay draws what this says.
//
// The readout is off by default, is never saved, and is toggled by holding L3 and R3 together for one second (HoldToggle).
#pragma once

#include <cstdio>
#include <deque>
#include <string>

namespace dm {

constexpr float kFrameBudgetMs = 16.7f;   // one frame at 60 Hz
constexpr float kFrameWindow = 2.0f;      // seconds the average and the worst are taken over
constexpr float kFrameLogEvery = 10.0f;   // seconds between log lines while the readout is on
constexpr float kFrameHold = 1.0f;        // seconds L3 and R3 are held to toggle the readout

// The last kFrameWindow seconds of frames. Time moves only through push(), so a test or the fixed-step preview is exact.
class FrameStats {
public:
	struct Reading {
		float average_ms = 0.0f;
		float worst_ms = 0.0f;
		bool missed = false;   // a frame in the window took longer than the 60 Hz budget
		int frames = 0;
		bool valid() const { return frames > 0; }
	};

	void push(float ms) {
		frames_.push_back(ms);
		total_ += static_cast<double>(ms) * 0.001;
		while (frames_.size() > 1 && total_ - static_cast<double>(frames_.front()) * 0.001 >= static_cast<double>(kFrameWindow)) {
			total_ -= static_cast<double>(frames_.front()) * 0.001;
			frames_.pop_front();
		}
		since_log_ += static_cast<double>(ms) * 0.001;
		if (ms > worst_since_log_)
			worst_since_log_ = ms;
		if (ms > kFrameBudgetMs + kSlack)
			missed_since_log_++;
		frames_since_log_++;
	}

	Reading reading() const {
		Reading r;
		r.frames = static_cast<int>(frames_.size());
		if (frames_.empty())
			return r;
		double sum = 0.0;
		for (float f : frames_) {
			sum += f;
			if (f > r.worst_ms)
				r.worst_ms = f;
		}
		r.average_ms = static_cast<float>(sum / static_cast<double>(frames_.size()));
		r.missed = r.worst_ms > kFrameBudgetMs + kSlack;
		return r;
	}

	// The line to log now, or an empty string: once every kFrameLogEvery seconds, summing up those seconds
	std::string take_log_line() {
		if (since_log_ < static_cast<double>(kFrameLogEvery) || frames_since_log_ == 0)
			return std::string();
		char line[160];
		std::snprintf(line, sizeof line, "frame time: average %.1f ms, worst %.1f ms, %d of %d frames over %.1f ms",
		              since_log_ * 1000.0 / frames_since_log_, static_cast<double>(worst_since_log_), missed_since_log_,
		              frames_since_log_, static_cast<double>(kFrameBudgetMs));
		since_log_ = 0.0;
		worst_since_log_ = 0.0f;
		missed_since_log_ = 0;
		frames_since_log_ = 0;
		return line;
	}

	void clear() { *this = FrameStats(); }

private:
	// A display that refreshes at 60.00 Hz gives frames of 16.67 ms with a little jitter: only a frame clearly past the
	// budget counts as missed
	static constexpr float kSlack = 0.8f;

	std::deque<float> frames_;
	double total_ = 0.0;   // seconds the window holds
	double since_log_ = 0.0;
	float worst_since_log_ = 0.0f;
	int missed_since_log_ = 0;
	int frames_since_log_ = 0;
};

// L3 and R3 held together for one second toggle the readout. Needs both held the whole second; a release starts over, and the
// toggle fires once per hold (it must be let go before it can fire again).
class HoldToggle {
public:
	// `held` is whether both buttons are down this frame. Returns true on the frame the hold reaches its second.
	bool step(bool held, float dt) {
		if (!held) {
			age_ = 0.0f;
			fired_ = false;
			return false;
		}
		age_ += dt;
		if (!fired_ && age_ >= kFrameHold) {
			fired_ = true;
			return true;
		}
		return false;
	}
	// 0..1 how far the hold has come (for a hint), 0 when nothing is held
	float progress() const { return fired_ ? 1.0f : age_ / kFrameHold; }

private:
	float age_ = 0.0f;
	bool fired_ = false;
};

} // namespace dm
