// Motion between places (Polish P2): the timing curves of every move the title makes that is not a focus change. GPU-free and
// host-tested; the kit draws what these numbers say.
//
//   - Presence: a panel or dialog's 0..1 amount. It opens on the theme's spring (omega 18, damping 0.9) and closes faster
//     (omega 30, no overshoot). Under Reduce motion it is a plain linear fade (0.12 s in, 0.08 s out).
//   - panel_scale(): a panel grows from 0.96 to 1.0 as it opens (only without Reduce motion).
//   - SectionSwap: the content of two rail sections changing places over about 220 ms, staggered so text is never on text: the
//     outgoing one fades and slides 24 px against the rail's direction in the first 40%, the incoming one rises 24 px from the
//     rail's side and fades in over the rest.
//   - art_zoom(): the full-screen art of the Install details comes in with a slow zoom (1.06 -> 1.0 over 1.2 s) and then
//     breathes very slowly.
//   - light_follow(): how fast the amber light chases the focus (no more than about 120 ms behind it).
#pragma once

#include <algorithm>
#include <cmath>

namespace dm {

constexpr float kMotionOmega = 18.0f;    // theme.hpp: the springs of the title
constexpr float kMotionDamping = 0.9f;
constexpr float kCloseOmega = 30.0f;     // closing is faster, and does not overshoot
constexpr float kPanelFrom = 0.96f;      // a panel opens from this scale
constexpr float kSwapDistance = 24.0f;   // px a section's content travels when it changes places
constexpr float kFadeIn = 0.12f;         // Reduce motion: plain fades
constexpr float kFadeOut = 0.08f;
constexpr float kLightLag = 0.12f;       // s: the light's time constant toward the focus

// One step of a damped spring toward `target`: the exact solution (so it is the same at any frame rate), underdamped for
// damping < 1 and critically damped from 1 on.
inline void spring_step(float &value, float &velocity, float target, float dt, float omega, float damping) {
	if (dt <= 0.0f)
		return;
	const double w = omega, z = damping;
	const double x0 = static_cast<double>(value) - target, v0 = velocity;
	double x, v;
	if (z >= 1.0) {
		const double e = std::exp(-w * dt);
		x = (x0 + (v0 + w * x0) * dt) * e;
		v = (v0 - (v0 + w * x0) * w * dt) * e;
	} else {
		const double wd = w * std::sqrt(1.0 - z * z);
		const double e = std::exp(-z * w * dt), c = std::cos(wd * dt), s = std::sin(wd * dt);
		const double b = (v0 + z * w * x0) / wd;
		x = e * (x0 * c + b * s);
		v = e * (-z * w * (x0 * c + b * s) - x0 * wd * s + b * wd * c);
	}
	value = static_cast<float>(target + x);
	velocity = static_cast<float>(v);
	if (std::fabs(value - target) < 1e-4f && std::fabs(velocity) < 1e-3f) {
		value = target;
		velocity = 0.0f;
	}
}

// The 0..1 amount of a panel or dialog. It reads as a float, so a section can keep using `smooth01(details_amount_)`.
struct Presence {
	float value = 0.0f;
	float velocity = 0.0f;

	Presence() = default;
	Presence(float v) : value(v) {}   // NOLINT: a float is an amount at rest
	Presence &operator=(float v) {
		value = v;
		velocity = 0.0f;
		return *this;
	}
	operator float() const { return value; }   // NOLINT

	void step(bool open, float dt, bool reduced) {
		const float target = open ? 1.0f : 0.0f;
		if (reduced) {
			const float rate = dt / (open ? kFadeIn : kFadeOut);
			value = value < target ? std::min(target, value + rate) : std::max(target, value - rate);
			velocity = 0.0f;
		} else if (open) {
			spring_step(value, velocity, target, dt, kMotionOmega, kMotionDamping);
		} else {
			spring_step(value, velocity, target, dt, kCloseOmega, 1.0f);
		}
		value = std::clamp(value, -0.02f, 1.02f);
	}
};

// The scale a panel is drawn at for an amount of 0..1; Reduce motion keeps it at 1 (the fade alone says it opened)
inline float panel_scale(float amount, bool reduced) {
	if (reduced)
		return 1.0f;
	return kPanelFrom + (1.0f - kPanelFrom) * std::clamp(amount, 0.0f, 1.0f);
}

// A panel is its backing (the glass, its cover and the dim of what is behind) and its content (the text and the buttons). The backing
// leads: it reaches full cover by about 35% of the opening and the content fades in after it, so what is behind never shows through
// the panel's own text. Closing runs the same curves backwards (content out first, then the backing).
inline float backing_alpha(float amount) {
	const float t = std::clamp(amount / 0.35f, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}
inline float content_alpha(float amount) {
	const float t = std::clamp((amount - 0.30f) / 0.70f, 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

// What a section's content is drawn with while two sections change places: opacity and vertical offset
struct Pose {
	float alpha = 1.0f;
	float dy = 0.0f;
};

class SectionSwap {
public:
	// The content changed places. dir is the rail's direction: +1 down the rail (the new section is lower), -1 up.
	// keep_leaving: the caller goes on with the section that was leaving (only when leaving() was true) as the outgoing one
	void start(int dir, bool reduced, bool keep_leaving = false) {
		// a swap that is still going on is not cut off: the outgoing content starts where the one before it was on screen (the incoming one,
		// or the one that was still leaving)
		carry_ = keep_leaving && leaving() ? outgoing().alpha : (active_ ? incoming().alpha : 1.0f);
		dir_ = dir >= 0 ? 1 : -1;
		reduced_ = reduced;
		p_ = 0.0f;
		v_ = 0.0f;
		active_ = true;
	}
	void update(float dt) {
		if (!active_)
			return;
		if (reduced_) {
			p_ += dt / kFadeIn;
		} else {
			spring_step(p_, v_, 1.0f, dt, kMotionOmega, kMotionDamping);
		}
		if (p_ >= 0.995f && (reduced_ || std::fabs(v_) < 0.02f)) {
			active_ = false;
			p_ = 1.0f;
		}
	}
	bool active() const { return active_; }
	// In the first part of a swap the section that is leaving is still on screen and the one that arrives is not there yet. A new swap
	// that starts now can go on with the leaving section (the caller keeps it as the outgoing one, start's keep_leaving) instead of making
	// it vanish at once.
	bool leaving() const { return active_ && progress() < kOutShare; }
	float progress() const { return std::clamp(p_, 0.0f, 1.0f); }
	// The two layers are staggered so text never sits on text: the outgoing content fades out and slides up to 24 px opposite to
	// the rail's direction over the first 40% of the move, the incoming one rises from the rail's side and fades in over the
	// remaining 60%. At the join (40%) neither is there, so at any moment at most one of them is above 25% opacity.
	static constexpr float kOutShare = 0.4f;
	Pose outgoing() const {
		const float q = std::clamp(progress() / kOutShare, 0.0f, 1.0f);
		Pose pose;
		pose.alpha = carry_ * (1.0f - smooth(q));
		pose.dy = reduced_ ? 0.0f : -static_cast<float>(dir_) * kSwapDistance * q;
		return pose;
	}
	Pose incoming() const {
		const float q = std::clamp((progress() - kOutShare) / (1.0f - kOutShare), 0.0f, 1.0f);
		Pose pose;
		pose.alpha = smooth(q);
		pose.dy = reduced_ ? 0.0f : static_cast<float>(dir_) * kSwapDistance * (1.0f - q);
		return pose;
	}

private:
	static float smooth(float t) {
		t = std::clamp(t, 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}
	bool active_ = false, reduced_ = false;
	int dir_ = 1;
	float p_ = 1.0f, v_ = 0.0f, carry_ = 1.0f;
};

// The zoom of a full-screen picture t seconds after it appeared: 1.06 settling to 1.0 over 1.2 s, then a very slow breath
// (up to +1.2%, one cycle in 48 s). Reduce motion: 1.0, still.
inline float art_zoom(float t, bool reduced) {
	if (reduced)
		return 1.0f;
	t = std::max(t, 0.0f);
	const float u = std::min(t / 1.2f, 1.0f);
	const float settle = 1.0f - u;
	const float in = 0.06f * settle * settle * settle;   // ease out
	const float breath = 0.012f * (0.5f - 0.5f * std::cos(std::max(t - 1.2f, 0.0f) * 6.2831853f / 48.0f));
	return 1.0f + in + breath;
}
// How far the picture drifts sideways, as a fraction of the zoom it has to spare ((zoom - 1) * width / 2): -1 .. 1
inline float art_drift(float t, bool reduced) {
	return reduced ? 0.0f : std::sin(std::max(t, 0.0f) * 6.2831853f / 70.0f);
}

// The amber light's position, one step toward the focus: an exponential approach with a time constant of kLightLag, so a held
// direction (a focus step every 110 ms) moves it evenly instead of in jumps, and it is within a tenth of a step of the focus
// 0.3 s after the last one
inline float light_follow(float value, float target, float dt) {
	if (dt <= 0.0f)
		return value;
	return target + (value - target) * std::exp(-dt / kLightLag);
}

} // namespace dm
