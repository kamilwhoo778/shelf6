// The amber light that follows the focus: where it is, how fast it gets there, and how much of it a surface gets (core/light.hpp).
#include "check.hpp"
#include "focus_depth.hpp"
#include "light.hpp"

#include <cmath>

using namespace dm;

namespace {
constexpr float kDt = 1.0f / 60.0f;

// two columns of 637 x 144 cards with 35 px between them and 24 px between rows, as the library lays them out
const LightBox kLeft{485.0f, 400.0f, 637.0f, 144.0f};
const LightBox kRight{1157.0f, 400.0f, 637.0f, 144.0f};
const LightBox kRightTop{1157.0f, 232.0f, 637.0f, 144.0f};
const LightBox kLeftBottom{485.0f, 736.0f, 637.0f, 144.0f};

FocusLight settled_on(const LightBox &box, float presence = 1.0f) {
	FocusLight light;
	light.aim(box, presence);
	for (int i = 0; i < 120; i++)
		light.update(kDt, false);
	return light;
}
} // namespace

TEST(the_light_starts_on_its_first_item_and_does_not_slide_in_from_nowhere) {
	FocusLight light;
	light.aim(kLeft, 1.0f);
	CHECK(light.box().x == kLeft.x);
	CHECK(light.box().y == kLeft.y);
	CHECK(light.box().w == kLeft.w);
	light.update(kDt, false);
	CHECK(std::fabs(light.box().x - kLeft.x) < 0.01f);
}

TEST(the_light_is_on_the_item_a_third_of_a_second_after_the_focus_moved) {
	FocusLight light = settled_on(kLeft);
	light.aim(kRight, 1.0f);
	float t = 0.0f, at_90 = -1.0f;
	for (int i = 0; i < 60; i++) {
		light.update(kDt, false);
		t += kDt;
		const float done = (light.box().x - kLeft.x) / (kRight.x - kLeft.x);
		if (done >= 0.9f && at_90 < 0.0f)
			at_90 = t;
	}
	CHECK(at_90 > 0.0f);
	CHECK(at_90 < 0.30f);   // the card's own lift is on the same spring: it takes about as long
	CHECK(std::fabs(light.box().x - kRight.x) < 0.5f);
	CHECK(std::fabs(light.box().w - kRight.w) < 0.5f);
}

TEST(the_light_moves_on_the_spring_of_the_cards_lift) {
	// the lift is a DepthSpring (core/focus_depth.hpp): the same omega and damping, so the same curve, frame by frame
	FocusLight light = settled_on({0.0f, 0.0f, 100.0f, 100.0f});
	light.aim({100.0f, 0.0f, 100.0f, 100.0f}, 1.0f);
	DepthSpring lift;
	lift.snap(0.0f);
	lift.target = 100.0f;
	for (int i = 0; i < 40; i++) {
		light.update(kDt, false);
		lift.update(kDt);
		CHECK(std::fabs(light.box().x - lift.value) < 0.05f);
	}
}

TEST(on_a_steady_move_the_light_trails_the_focus_by_no_more_than_120_ms) {
	// the focus travels at 1500 px/s (a scroll, or a held pad on a long list): a spring of omega 18 and damping 0.9 trails a steady
	// move by 2 x damping / omega = 0.1 s, which is where the light settles
	FocusLight light;
	LightBox target = kLeft;
	light.aim(target, 1.0f);
	const float speed = 1500.0f;
	float lag = 0.0f;
	for (int frame = 0; frame < 120; frame++) {
		target.y += speed * kDt;
		light.aim(target, 1.0f);
		light.update(kDt, false);
		lag = (target.y - light.box().y) / speed;
	}
	CHECK(lag > 0.08f && lag < 0.12f);
}

TEST(on_a_held_direction_the_light_is_never_far_behind_the_focus) {
	// the focus steps one card (168 px) every 110 ms, as a held pad does: it is a staircase, which is half a step ahead of the steady
	// move it averages to, so the light is about 0.15 s behind the stair on average and never more than 0.27 s
	FocusLight light;
	LightBox target = kLeft;
	light.aim(target, 1.0f);
	const float speed = 168.0f / 0.11f;
	float worst = 0.0f, sum = 0.0f;
	int n = 0;
	for (int frame = 0; frame < 240; frame++) {
		if (frame % 7 == 0)
			target.y += 168.0f;
		light.aim(target, 1.0f);
		light.update(kDt, false);
		if (frame > 60) {
			const float lag = (target.y - light.box().y) / speed;
			worst = std::max(worst, lag);
			sum += lag;
			n++;
		}
	}
	CHECK(sum / static_cast<float>(n) < 0.17f);
	CHECK(worst < 0.27f);
}

TEST(a_held_direction_moves_the_light_evenly) {
	FocusLight light;
	LightBox target = kLeft;
	light.aim(target, 1.0f);
	float slowest = 1e9f, fastest = 0.0f;
	for (int frame = 0; frame < 160; frame++) {
		if (frame % 7 == 0)
			target.y += 168.0f;
		light.aim(target, 1.0f);
		const float before = light.box().y;
		light.update(kDt, false);
		if (frame > 40) {
			const float step = light.box().y - before;
			slowest = std::min(slowest, step);
			fastest = std::max(fastest, step);
		}
	}
	CHECK(slowest > 0.0f);   // never stalls, never goes back
	CHECK(fastest / slowest < 6.0f);
}

TEST(under_reduce_motion_the_light_goes_to_the_focus_at_once_and_does_nothing_of_its_own) {
	FocusLight light = settled_on(kLeft);
	light.aim(kRight, 1.0f);
	light.update(kDt, true);
	CHECK(light.box().x == kRight.x);
	CHECK(light.box().y == kRight.y);
	CHECK(light.presence() == 1.0f);
	light.aim(kLeft, 0.0f);
	light.update(kDt, true);
	CHECK(light.presence() == 0.0f);
}

TEST(with_no_light_the_presence_fades_and_the_item_stays_where_it_was) {
	FocusLight light = settled_on(kLeft);
	light.aim(kLeft, 0.0f);
	for (int i = 0; i < 4; i++)
		light.update(kDt, false);
	CHECK(light.presence() > 0.3f && light.presence() < 0.9f);
	for (int i = 0; i < 120; i++)
		light.update(kDt, false);
	CHECK(light.presence() == 0.0f);
	CHECK(light.box().x == kLeft.x);
	CHECK(light.bloom() == 0.0f);
	CHECK(light.on(kRight).amount == 0.0f);
}

TEST(a_light_that_was_not_seen_is_placed_on_its_next_item_not_slid_to_it) {
	FocusLight light = settled_on(kLeft);
	light.aim(kLeft, 0.0f);
	for (int i = 0; i < 120; i++)
		light.update(kDt, false);
	light.aim(kRightTop, 1.0f);
	CHECK(light.box().x == kRightTop.x);
	CHECK(light.box().y == kRightTop.y);
}

TEST(a_point_has_no_bloom_a_card_has_the_whole_of_it_a_chip_a_gentle_one) {
	CHECK(settled_on({960.0f, 380.0f, 0.0f, 0.0f}).bloom() == 0.0f);
	const FocusLight card = settled_on(kLeft);
	CHECK(std::fabs(card.bloom() - 1.0f) < 1e-4f);
	CHECK(std::fabs(card.reach() - 1.0f) < 1e-4f);
	const FocusLight chip = settled_on({1000.0f, 150.0f, 90.0f, 50.0f});
	CHECK(chip.reach() < 0.5f);
	CHECK(chip.bloom() > 0.4f && chip.bloom() < 0.6f);   // a little over half of a card's
	const FocusLight rail = settled_on({112.0f, 166.0f, 288.0f, 80.0f}, 0.75f);
	CHECK(rail.reach() > chip.reach() && rail.reach() < card.reach());   // a smaller, gentler light
	CHECK(rail.bloom() < card.bloom());
}

TEST(the_breathing_scales_the_bloom_and_nothing_else) {
	FocusLight light = settled_on(kLeft);
	light.set_gain(1.1f);
	CHECK(std::fabs(light.bloom() - 1.1f) < 1e-4f);
	CHECK(light.box().x == kLeft.x);
	light.set_gain(0.9f);
	CHECK(std::fabs(light.bloom() - 0.9f) < 1e-4f);
}

TEST(the_lit_item_itself_gets_the_rim_and_not_a_sheen_from_a_side) {
	const FocusLight light = settled_on(kLeft);
	const Sheen self = light.on(kLeft);
	CHECK(self.self > 0.99f);
	// the card's lift (1.035) is inside the light's box: still itself
	const LightBox lifted{kLeft.x - 11.0f, kLeft.y - 2.5f, kLeft.w + 22.0f, kLeft.h + 5.0f};
	CHECK(settled_on(lifted).on(kLeft).self > 0.95f);
	CHECK(light.on(kRight).self == 0.0f);
	CHECK(light.on(kLeftBottom).self == 0.0f);
	// a big panel the lit item sits in is not lit "itself"
	const LightBox rail{96.0f, 54.0f, 320.0f, 880.0f};
	CHECK(settled_on({112.0f, 166.0f, 288.0f, 80.0f}).on(rail).self == 0.0f);
}

TEST(a_neighbour_is_lit_from_the_side_that_faces_the_light) {
	const FocusLight left = settled_on(kLeft);
	const Sheen east = left.on(kRight);   // the card to its right: lit on its left side
	CHECK(east.dx == -1.0f && east.dy == 0.0f);
	const Sheen south = left.on(kLeftBottom);   // the card below: lit on its top
	CHECK(south.dy == -1.0f && south.dx == 0.0f);
	const FocusLight right = settled_on(kRight);
	const Sheen west = right.on(kLeft);
	CHECK(west.dx == 1.0f && west.dy == 0.0f);
	const Sheen north = settled_on(kLeftBottom).on(kLeft);
	CHECK(north.dy == 1.0f);
}

TEST(the_sheen_is_strongest_next_to_the_lit_item_and_gone_at_350_px) {
	const FocusLight light = settled_on(kLeft);
	const float next_to = light.on(kRight).amount;     // 35 px away
	CHECK(next_to > 0.85f);
	float last = 1.0f;
	for (float gap = 0.0f; gap <= 400.0f; gap += 10.0f) {
		const LightBox s{kLeft.x + kLeft.w + gap, kLeft.y, 300.0f, 144.0f};
		const float a = light.on(s).amount;
		CHECK(a <= last + 1e-6f);   // never rises with the distance
		last = a;
		if (gap >= 350.0f)
			CHECK(a == 0.0f);
	}
	CHECK(light.on({kLeft.x + kLeft.w + 175.0f, kLeft.y, 300.0f, 144.0f}).amount > 0.1f);
	// the second row of the other column is 35 px and 24 px away diagonally: still lit; a card three rows down is nearly out of reach
	CHECK(light.on(kRightTop).amount > 0.6f);
	CHECK(light.on({485.0f, 400.0f + 3.0f * 168.0f, 637.0f, 144.0f}).amount < 0.1f);
}

TEST(the_rim_moves_over_with_the_light) {
	FocusLight light = settled_on(kLeft);
	light.aim(kRight, 1.0f);
	CHECK(light.on(kLeft).self > 0.99f);
	CHECK(light.on(kRight).self == 0.0f);
	float left = 1.0f, right = 0.0f;
	bool between = false;
	for (int i = 0; i < 40; i++) {
		light.update(kDt, false);
		const float l = light.on(kLeft).self, r = light.on(kRight).self;
		CHECK(l <= left + 1e-4f);    // the old card's rim only goes
		CHECK(r >= right - 1e-4f);   // the new card's only comes
		left = l;
		right = r;
		if (l < 0.99f && r < 0.99f)
			between = true;
	}
	CHECK(between);
	CHECK(light.on(kRight).self > 0.99f);
	CHECK(light.on(kLeft).self == 0.0f);
}

TEST(a_dialog_dims_the_light_and_a_gentler_light_lights_less) {
	const FocusLight full = settled_on(kLeft, 1.0f);
	const FocusLight dim = settled_on(kLeft, 0.35f);
	CHECK(dim.on(kRight).amount < 0.4f * full.on(kRight).amount + 1e-6f);
	CHECK(dim.bloom() < 0.4f);
}

TEST_MAIN()
