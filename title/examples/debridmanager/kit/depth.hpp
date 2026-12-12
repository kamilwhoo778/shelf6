// Draws an item with its focus depth (core/focus_depth.hpp): scaled about its own centre, tinted a touch darker
// when it is a neighbour of the focused one.
//
//   {
//       DepthScope scope(list, card, depth, i);       // pops on leaving the block
//       paint.panel(card);
//       hui::ui::text(list, font, label, x, y, 28.0f, scope.tint(k.text));
//   }
#pragma once

#include "../core/focus_depth.hpp"
#include "gfx/draw_list.hpp"

namespace dm::ui {

// c with its colour scaled down by `dim` (0..1); the alpha is kept
inline hui::gfx::Color dimmed(hui::gfx::Color c, float dim) {
	const float f = 1.0f - dim;
	return hui::gfx::Color{c.r * f, c.g * f, c.b * f, c.a};
}

class DepthScope {
public:
	DepthScope(hui::gfx::DrawList &list, const hui::gfx::Rect &rect, const FocusDepth &depth, int index)
	    : list_(list), dim_(depth.dim(index)) {
		list_.push_transform(depth.scale(index), rect.cx(), rect.cy(), 0.0f, 0.0f);
	}
	~DepthScope() { list_.pop_transform(); }
	DepthScope(const DepthScope &) = delete;
	DepthScope &operator=(const DepthScope &) = delete;

	hui::gfx::Color tint(hui::gfx::Color c) const { return dimmed(c, dim_); }
	float dim() const { return dim_; }

private:
	hui::gfx::DrawList &list_;
	float dim_;
};

} // namespace dm::ui
