// Focus depth: the focused item of a group steps toward the viewer, its neighbours step back and dim a little.
//
//   focused     scale 1.035, not dimmed
//   the others  scale 0.985, 8% dimmer (only while something in the group is focused)
//   nothing focused: everything rests at scale 1, undimmed
//
// Each value is on a spring (omega 18, damping ratio 0.9: a hair of overshoot). With Reduce motion the values
// still change, but at once, so nothing moves. No GPU and no kit: kit/depth.hpp turns the values into a transform
// and a tint. The rail uses one group; every section keeps one for its cards.
//
//   FocusDepth depth(count);                       // once
//   depth.focus(index);                            // every frame: the focused item's index, or -1
//   depth.update(dt, context.reduced_motion);      // every frame
//   DepthScope scope(list, card_rect, depth, i);   // while drawing card i (kit/depth.hpp)
//
// A group of thousands (the library's grid) calls window(first, last) every frame with the items on screen: only those are
// stepped, and an item outside it reads as the value it would have settled at.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace dm {

constexpr float kFocusScale = 1.035f;
constexpr float kNeighbourScale = 0.985f;
constexpr float kNeighbourDim = 0.08f;
constexpr float kDepthOmega = 18.0f;
constexpr float kDepthDamping = 0.9f;

// A damped spring toward a target, stepped with the exact solution of the underdamped oscillator, so it is the
// same at any frame rate
struct DepthSpring {
	float value = 1.0f, velocity = 0.0f, target = 1.0f;

	void snap(float v) {
		value = target = v;
		velocity = 0.0f;
	}
	void update(float dt) {
		const double w = kDepthOmega, z = kDepthDamping;
		const double wd = w * std::sqrt(1.0 - z * z);
		const double x0 = static_cast<double>(value) - target, v0 = velocity;
		const double e = std::exp(-z * w * dt), c = std::cos(wd * dt), s = std::sin(wd * dt);
		const double b = (v0 + z * w * x0) / wd;
		const double x = e * (x0 * c + b * s);
		// the derivative of e^{-zwt}(x0 cos wd t + b sin wd t)
		const double vel = e * (-z * w * (x0 * c + b * s) - x0 * wd * s + b * wd * c);
		value = static_cast<float>(target + x);
		velocity = static_cast<float>(vel);
		if (std::fabs(value - target) < 1e-4f && std::fabs(velocity) < 1e-3f)
			snap(target);
	}
};

class FocusDepth {
public:
	FocusDepth() = default;
	explicit FocusDepth(int count) { resize(count); }

	// The number of items; new ones start at rest
	void resize(int count) {
		scale_.resize(static_cast<size_t>(std::max(count, 0)));
		dim_.resize(scale_.size());
		retarget();
		snap();
	}
	int count() const { return static_cast<int>(scale_.size()); }

	// Only the items in [first, last) are stepped from now on (the others read as settled); one that enters the window
	// starts settled. Without a call every item is in it.
	void window(int first, int last) {
		const int old_first = lo(), old_last = hi();
		win_first_ = std::max(first, 0);
		win_last_ = std::max(last, win_first_);
		for (int i = lo(); i < hi(); i++)
			if (i < old_first || i >= old_last) {
				settle(i);
				scale_[static_cast<size_t>(i)].snap(scale_[static_cast<size_t>(i)].target);
				dim_[static_cast<size_t>(i)].snap(dim_[static_cast<size_t>(i)].target);
			}
	}
	// How many items update() steps: the work of a frame
	int active() const { return hi() - lo(); }

	// Which item has the focus: -1 for none (an out-of-range index counts as none)
	void focus(int index) {
		focused_ = index >= 0 && index < count() ? index : -1;
		retarget();
	}
	int focused() const { return focused_; }

	void update(float dt, bool reduced) {
		if (reduced) {
			snap();
			return;
		}
		for (int i = lo(); i < hi(); i++) {
			scale_[static_cast<size_t>(i)].update(dt);
			dim_[static_cast<size_t>(i)].update(dt);
		}
	}
	void snap() {
		for (int i = lo(); i < hi(); i++) {
			scale_[static_cast<size_t>(i)].snap(scale_[static_cast<size_t>(i)].target);
			dim_[static_cast<size_t>(i)].snap(dim_[static_cast<size_t>(i)].target);
		}
	}

	// What to draw item i with: the scale about its centre, and the fraction (0..0.08) to darken its colours by
	float scale(int i) const {
		if (!valid(i))
			return 1.0f;
		return in_window(i) ? scale_[static_cast<size_t>(i)].value : settled_scale(i);
	}
	float dim(int i) const {
		if (!valid(i))
			return 0.0f;
		return std::max(in_window(i) ? dim_[static_cast<size_t>(i)].value : settled_dim(i), 0.0f);
	}

private:
	bool valid(int i) const { return i >= 0 && i < count(); }
	int lo() const { return std::min(win_first_, count()); }
	int hi() const { return std::min(win_last_, count()); }
	bool in_window(int i) const { return i >= lo() && i < hi(); }
	float settled_scale(int i) const { return focused_ < 0 ? 1.0f : i == focused_ ? kFocusScale : kNeighbourScale; }
	float settled_dim(int i) const { return focused_ < 0 || i == focused_ ? 0.0f : kNeighbourDim; }
	void settle(int i) {
		scale_[static_cast<size_t>(i)].target = settled_scale(i);
		dim_[static_cast<size_t>(i)].target = settled_dim(i);
	}
	void retarget() {
		for (int i = lo(); i < hi(); i++)
			settle(i);
	}

	std::vector<DepthSpring> scale_, dim_;
	int focused_ = -1;
	int win_first_ = 0;
	int win_last_ = std::numeric_limits<int>::max();
};

} // namespace dm
