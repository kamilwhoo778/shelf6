// Motion between places: the panels' presence, the section swap, the art's zoom, the light's lag (core/motion.hpp).
#include "check.hpp"
#include "motion.hpp"

#include <cmath>

using namespace dm;

namespace {
constexpr float kDt = 1.0f / 60.0f;

float seconds_until(Presence &p, bool open, float level, bool above) {
	float t = 0.0f;
	for (int i = 0; i < 600; i++) {
		p.step(open, kDt, false);
		t += kDt;
		if (above ? p.value >= level : p.value <= level)
			return t;
	}
	return 99.0f;
}
} // namespace

TEST(a_panel_opens_on_the_theme_spring_in_a_quarter_second) {
	Presence p;
	float peak = 0.0f;
	for (int i = 0; i < 15; i++) {   // 0.25 s
		p.step(true, kDt, false);
		peak = std::max(peak, p.value);
	}
	CHECK(p.value > 0.96f);
	CHECK(peak < 1.01f);   // damping 0.9: a hair of overshoot at most
	for (int i = 0; i < 120; i++)
		p.step(true, kDt, false);
	CHECK(p.value == 1.0f);
}

TEST(a_panel_closes_faster_than_it_opens_and_without_overshoot) {
	Presence open;
	const float t_open = seconds_until(open, true, 0.95f, true);
	Presence close(1.0f);
	const float t_close = seconds_until(close, false, 0.05f, false);
	CHECK(t_close < t_open);
	CHECK(t_close < 0.2f);
	Presence p(1.0f);
	float lowest = 1.0f;
	for (int i = 0; i < 90; i++) {
		p.step(false, kDt, false);
		lowest = std::min(lowest, p.value);
	}
	CHECK(lowest >= -0.001f);   // critically damped: it does not swing below 0
	CHECK(p.value == 0.0f);
}

TEST(a_panel_follows_the_same_curve_at_any_frame_rate) {
	Presence a, b;
	for (int i = 0; i < 12; i++)
		a.step(true, 1.0f / 60.0f, false);
	for (int i = 0; i < 24; i++)
		b.step(true, 1.0f / 120.0f, false);
	CHECK(std::fabs(a.value - b.value) < 1e-3f);
}

TEST(reduce_motion_makes_a_panel_a_plain_linear_fade_with_no_scale) {
	Presence p;
	for (int i = 0; i < 4; i++)
		p.step(true, 0.03f, true);   // 0.12 s
	CHECK(p.value == 1.0f);
	Presence half;
	half.step(true, 0.06f, true);
	CHECK(std::fabs(half.value - 0.5f) < 1e-4f);
	CHECK(panel_scale(0.0f, true) == 1.0f);
	CHECK(panel_scale(0.5f, true) == 1.0f);
}

TEST(a_panel_grows_from_96_percent_to_full_size) {
	CHECK(std::fabs(panel_scale(0.0f, false) - 0.96f) < 1e-6f);
	CHECK(std::fabs(panel_scale(1.0f, false) - 1.0f) < 1e-6f);
	CHECK(panel_scale(0.5f, false) > 0.96f && panel_scale(0.5f, false) < 1.0f);
	CHECK(panel_scale(1.2f, false) == 1.0f);   // a spring's overshoot never makes it bigger
}

TEST(a_presence_reads_as_a_float_and_a_float_sets_it_at_rest) {
	Presence p;
	p.step(true, kDt, false);
	CHECK(p > 0.0f);
	p = 0.0f;
	CHECK(p == 0.0f);
	CHECK(p.velocity == 0.0f);
	const float x = Presence(0.25f);
	CHECK(x == 0.25f);
}

TEST(sections_changing_places_take_about_220_ms) {
	SectionSwap s;
	s.start(1, false);
	CHECK(s.active());
	// the first instant: the old one is whole, the new one not there
	CHECK(s.outgoing().alpha == 1.0f);
	CHECK(s.incoming().alpha == 0.0f);
	CHECK(std::fabs(s.incoming().dy - 24.0f) < 1e-4f);
	float t = 0.0f;
	while (s.active() && t < 1.0f) {
		s.update(kDt);
		t += kDt;
	}
	CHECK(t > 0.15f && t < 0.40f);
	CHECK(s.outgoing().alpha == 0.0f);
	CHECK(std::fabs(s.incoming().alpha - 1.0f) < 1e-6f);
	CHECK(std::fabs(s.incoming().dy) < 1e-3f);
}

TEST(the_outgoing_content_slides_against_the_rail_and_the_incoming_rises_from_its_side) {
	SectionSwap down, up;
	down.start(1, false);
	up.start(-1, false);
	for (int i = 0; i < 6; i++) {
		down.update(kDt);
		up.update(kDt);
	}
	CHECK(down.outgoing().dy < 0.0f);   // down the rail: the old content goes up
	CHECK(down.outgoing().dy > -24.0f);
	CHECK(down.incoming().dy > 0.0f);   // and the new one comes up from below
	CHECK(up.outgoing().dy > 0.0f);
	CHECK(up.incoming().dy < 0.0f);
	CHECK(std::fabs(down.outgoing().dy + up.outgoing().dy) < 1e-4f);   // mirror images
}

TEST(a_swap_never_leaves_a_hole_in_the_middle) {
	SectionSwap s;
	s.start(1, false);
	float worst = 9.0f;
	for (int i = 0; i < 20; i++) {
		s.update(kDt);
		// one minus the product of what is missing from each: how much of the picture is there
		const float shown = 1.0f - (1.0f - s.outgoing().alpha) * (1.0f - s.incoming().alpha);
		worst = std::min(worst, shown);
	}
	CHECK(worst > 0.74f);
}

TEST(a_swap_started_during_a_swap_keeps_the_picture_continuous) {
	SectionSwap s;
	s.start(1, false);
	for (int i = 0; i < 5; i++)
		s.update(kDt);
	const float visible = s.incoming().alpha;
	s.start(1, false);
	CHECK(std::fabs(s.outgoing().alpha - visible) < 1e-5f);   // the new outgoing starts as bright as the incoming was
	CHECK(s.incoming().alpha == 0.0f);
}

TEST(reduce_motion_turns_the_swap_into_a_plain_crossfade) {
	SectionSwap s;
	s.start(1, true);
	for (int i = 0; i < 3; i++)
		s.update(kDt);
	CHECK(s.outgoing().dy == 0.0f);
	CHECK(s.incoming().dy == 0.0f);
	CHECK(s.active());
	for (int i = 0; i < 20; i++)
		s.update(kDt);
	CHECK(!s.active());   // 0.12 s
}

TEST(the_art_zooms_from_106_to_100_percent_in_1_2_s_then_breathes_slowly) {
	CHECK(std::fabs(art_zoom(0.0f, false) - 1.06f) < 1e-5f);
	CHECK(art_zoom(0.6f, false) < 1.06f && art_zoom(0.6f, false) > 1.0f);
	CHECK(std::fabs(art_zoom(1.2f, false) - 1.0f) < 1e-5f);
	float high = 0.0f, low = 9.0f;
	for (float t = 1.2f; t < 100.0f; t += 0.5f) {
		high = std::max(high, art_zoom(t, false));
		low = std::min(low, art_zoom(t, false));
	}
	CHECK(low >= 0.9999f);
	CHECK(high <= 1.0125f);   // very slow: at most +1.2%
	// slow: a half second at any time moves it by less than a quarter of a percent
	for (float t = 2.0f; t < 90.0f; t += 3.7f)
		CHECK(std::fabs(art_zoom(t + 0.5f, false) - art_zoom(t, false)) < 0.0025f);
	CHECK(art_zoom(0.0f, true) == 1.0f);
	CHECK(art_zoom(30.0f, true) == 1.0f);
	CHECK(art_drift(30.0f, true) == 0.0f);
}

TEST(the_light_is_within_120_ms_of_the_focus_in_the_sense_of_one_time_constant) {
	// it has covered 63% of the way after 120 ms, and is practically there (under 5%) after 0.36 s
	float x = 0.0f;
	for (int i = 0; i < 7; i++)   // 0.1167 s
		x = light_follow(x, 100.0f, kDt);
	CHECK(x > 60.0f);
	for (int i = 0; i < 15; i++)
		x = light_follow(x, 100.0f, kDt);
	CHECK(x > 95.0f);
	CHECK(light_follow(5.0f, 100.0f, 0.0f) == 5.0f);
}

TEST(a_held_direction_moves_the_light_evenly) {
	// the focus steps 650 px every 110 ms (a held direction on a wide grid); the light's speed between steps stays within a
	// narrow band instead of lurching: compare its per-frame step once it has caught the rhythm
	float x = 0.0f, target = 0.0f;
	float last = 0.0f, slowest = 1e9f, fastest = 0.0f;
	for (int frame = 0; frame < 120; frame++) {
		if (frame % 7 == 0)
			target += 650.0f;
		const float before = x;
		x = light_follow(x, target, kDt);
		if (frame > 40) {
			const float step = x - before;
			slowest = std::min(slowest, step);
			fastest = std::max(fastest, step);
		}
		last = x;
	}
	(void)last;
	CHECK(slowest > 0.0f);
	CHECK(fastest / slowest < 5.0f);   // never stalls, never runs away: (a hard jump would be unbounded)
	// and it is never more than 0.2 s of the focus's travel behind it (5570 px/s here)
	CHECK(target - x < 5570.0f * 0.2f);
}

TEST_MAIN()
