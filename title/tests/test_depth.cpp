// Focus depth: the focused item grows, its neighbours shrink and dim, on springs; Reduce motion snaps.
#include "check.hpp"
#include "focus_depth.hpp"

#include <cmath>

using namespace dm;

TEST(nothing_focused_rests_at_one) {
	FocusDepth d(4);
	for (int i = 0; i < 4; i++) {
		CHECK(d.scale(i) == 1.0f);
		CHECK(d.dim(i) == 0.0f);
	}
	CHECK_EQ(d.focused(), -1);
}

TEST(focus_settles_at_the_specified_values) {
	FocusDepth d(4);
	d.focus(2);
	for (int f = 0; f < 120; f++)
		d.update(1.0f / 60.0f, false);
	CHECK(std::fabs(d.scale(2) - 1.035f) < 1e-3f);
	CHECK(d.dim(2) == 0.0f);
	for (int i : {0, 1, 3}) {
		CHECK(std::fabs(d.scale(i) - 0.985f) < 1e-3f);
		CHECK(std::fabs(d.dim(i) - 0.08f) < 1e-3f);
	}
	d.focus(-1);
	for (int f = 0; f < 120; f++)
		d.update(1.0f / 60.0f, false);
	for (int i = 0; i < 4; i++) {
		CHECK(std::fabs(d.scale(i) - 1.0f) < 1e-3f);
		CHECK(d.dim(i) < 1e-3f);
	}
}

TEST(focus_moves_on_a_spring_not_at_once) {
	FocusDepth d(3);
	d.focus(0);
	d.update(1.0f / 60.0f, false);
	CHECK(d.scale(0) > 1.0f && d.scale(0) < 1.035f); // on its way
	CHECK(d.scale(1) < 1.0f && d.scale(1) > 0.985f);
}

TEST(spring_overshoots_a_hair_with_damping_point_nine) {
	FocusDepth d(2);
	d.focus(0);
	float peak = 0.0f;
	for (int f = 0; f < 120; f++) {
		d.update(1.0f / 60.0f, false);
		peak = std::max(peak, d.scale(0));
	}
	CHECK(peak > 1.035f);          // underdamped: it goes a little past
	CHECK(peak < 1.035f + 0.004f); // but only a hair
}

TEST(same_motion_at_any_frame_rate) {
	FocusDepth a(2), b(2);
	a.focus(1);
	b.focus(1);
	for (int f = 0; f < 15; f++)
		a.update(1.0f / 60.0f, false);
	for (int f = 0; f < 30; f++)
		b.update(1.0f / 120.0f, false);
	CHECK(std::fabs(a.scale(1) - b.scale(1)) < 2e-3f);
}

TEST(reduced_motion_changes_without_movement) {
	FocusDepth d(3);
	d.focus(1);
	d.update(1.0f / 60.0f, true);
	CHECK(d.scale(1) == 1.035f); // at once: no intermediate frames
	CHECK(d.scale(0) == 0.985f);
	CHECK(std::fabs(d.dim(0) - 0.08f) < 1e-6f);
}

TEST(out_of_range_focus_counts_as_none_and_resize_keeps_working) {
	FocusDepth d(2);
	d.focus(7);
	CHECK_EQ(d.focused(), -1);
	d.resize(5);
	d.focus(4);
	d.update(1.0f / 60.0f, true);
	CHECK(d.scale(4) == 1.035f);
	CHECK(d.scale(9) == 1.0f); // asked about an item that does not exist
}

TEST_MAIN()
