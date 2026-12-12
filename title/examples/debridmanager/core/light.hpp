// The amber light that follows the focus (debrid-manager: the focus light, made visible). GPU-free and host-tested; the shell feeds
// it the focused item's rectangle, and what it says is drawn three ways:
//
//   - a bloom around the lit item that spills into the gaps, the margins and the backdrop (the atmosphere shader draws it behind
//     the cards, from box(), reach() and level());
//   - a soft sheen on the surfaces near it, from the side that faces it (on(): how much, and from which side), so the neighbours look
//     lit by the focused card;
//   - a faint warm rim on the lit item's own top edge (on() of the item itself: `self`).
//
// The box moves on the same spring as a card's lift (core/focus_depth.hpp: omega 18, damping 0.9), so the light and the card arrive
// together; on a held direction it trails the focus by no more than about 0.1 s. Under Reduce motion it goes where the focus is at once
// and does nothing of its own (no breathing: the shell passes gain 1).
#pragma once

#include "motion.hpp"

#include <algorithm>
#include <cmath>

namespace dm {

constexpr float kSheenRange = 350.0f;   // px from the lit item's edge to where a surface gets no sheen
constexpr float kLightPlaced = 0.02f;   // below this presence the light is not seen: a new target is taken at once, not slid to

struct LightBox {
	float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;   // canvas px; zero size: a point (a light with no item)
	float cx() const { return x + w * 0.5f; }
	float cy() const { return y + h * 0.5f; }
	float area() const { return w * h; }
};

// What the light does to one surface
struct Sheen {
	float amount = 0.0f;   // 0..1: how lit it is by the light (0 at kSheenRange and beyond, or with the light off)
	float self = 0.0f;     // 0..1: the surface is the lit item itself (it gets the rim, not a sheen from a side)
	float dx = 0.0f;       // the side of the surface that faces the light: one of (-1, 0), (1, 0), (0, -1), (0, 1)
	float dy = 0.0f;
};

inline float smoothstep01(float lo, float hi, float v) {
	const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

// A small item (a chip, a rail row) carries a smaller, gentler light than a card: 1 for a card, down to 0.45 for a chip
inline float light_reach(const LightBox &b) {
	return 0.45f + 0.55f * smoothstep01(48.0f, 144.0f, std::min(b.w, b.h));
}

// Whether the item is big enough for a bloom at all: a point (no item) has none, a chip has it softly
inline float light_size_gate(const LightBox &b) { return smoothstep01(20.0f, 56.0f, std::min(b.w, b.h)); }

class FocusLight {
public:
	// Every frame: the lit item (a zero-size box is a point: no bloom) and how much light there is (0 none, 1 a card in the grid; the
	// rail's is gentler and a dialog over the grid dims it)
	void aim(const LightBox &target, float presence) {
		target_ = target;
		target_presence_ = std::clamp(presence, 0.0f, 1.0f);
		if (!placed_ || presence_ < kLightPlaced) {
			// nothing was seen: start there instead of sliding in from wherever it was last
			box_ = target;
			vx_ = vy_ = vw_ = vh_ = 0.0f;
			placed_ = true;
		}
	}

	void update(float dt, bool reduced) {
		if (reduced) {
			box_ = target_;
			vx_ = vy_ = vw_ = vh_ = 0.0f;
			presence_ = target_presence_;
			return;
		}
		spring_step(box_.x, vx_, target_.x, dt, kMotionOmega, kMotionDamping);
		spring_step(box_.y, vy_, target_.y, dt, kMotionOmega, kMotionDamping);
		spring_step(box_.w, vw_, target_.w, dt, kMotionOmega, kMotionDamping);
		spring_step(box_.h, vh_, target_.h, dt, kMotionOmega, kMotionDamping);
		box_.w = std::max(box_.w, 0.0f);
		box_.h = std::max(box_.h, 0.0f);
		if (dt > 0.0f)
			presence_ += (target_presence_ - presence_) * (1.0f - std::exp(-dt / (target_presence_ > presence_ ? 0.10f : 0.18f)));
		if (std::fabs(presence_ - target_presence_) < 1e-3f)
			presence_ = target_presence_;
	}

	// The light breathes a little (0.9 .. 1.1; 1 under Reduce motion)
	void set_gain(float gain) { gain_ = gain; }

	const LightBox &box() const { return box_; }
	const LightBox &target() const { return target_; }
	float presence() const { return presence_; }
	float gain() const { return gain_; }
	float reach() const { return light_reach(box_); }
	// What the bloom is drawn with: 0 with no item or no light; a chip or a tab (reach 0.45) carries a little over half of a card's, so
	// its neighbours' labels (text straight on the backdrop) stay readable
	float bloom() const { return presence_ * gain_ * light_size_gate(box_) * (0.55f + 0.45f * smoothstep01(0.45f, 1.0f, reach())); }

	// How the light falls on a surface: the sheen from the side facing it (at most 1 next to the lit item, 0 at kSheenRange), and
	// `self` when the surface is the lit item. Zero when the light is off.
	Sheen on(const LightBox &s) const {
		Sheen out;
		if (presence_ < 0.004f || s.w <= 0.0f || s.h <= 0.0f)
			return out;
		const LightBox &b = box_;
		const float ix = std::max(0.0f, std::min(s.x + s.w, b.x + b.w) - std::max(s.x, b.x));
		const float iy = std::max(0.0f, std::min(s.y + s.h, b.y + b.h) - std::max(s.y, b.y));
		const float overlap = ix * iy / std::max(std::max(s.area(), b.area()), 1.0f);
		out.self = smoothstep01(0.55f, 0.90f, overlap) * smoothstep01(20.0f, 56.0f, std::min(b.w, b.h));
		const float gx = std::max(0.0f, std::max(s.x - (b.x + b.w), b.x - (s.x + s.w)));
		const float gy = std::max(0.0f, std::max(s.y - (b.y + b.h), b.y - (s.y + s.h)));
		const float range = kSheenRange * (0.55f + 0.45f * reach());
		const float fall = 1.0f - smoothstep01(0.0f, range, std::sqrt(gx * gx + gy * gy));
		out.amount = presence_ * fall * fall;
		// the side that faces the light: along the axis it is further off, measured against the two sizes
		const float nx = (b.cx() - s.cx()) / (0.5f * (s.w + b.w));
		const float ny = (b.cy() - s.cy()) / (0.5f * (s.h + b.h));
		if (std::fabs(nx) >= std::fabs(ny))
			out.dx = nx < 0.0f ? -1.0f : 1.0f;
		else
			out.dy = ny < 0.0f ? -1.0f : 1.0f;
		return out;
	}

private:
	LightBox box_, target_;
	float vx_ = 0.0f, vy_ = 0.0f, vw_ = 0.0f, vh_ = 0.0f;
	float presence_ = 0.0f, target_presence_ = 0.0f;
	float gain_ = 1.0f;
	bool placed_ = false;
};

} // namespace dm
