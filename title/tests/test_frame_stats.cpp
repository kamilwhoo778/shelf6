// The frame-time readout (core/frame_stats.hpp): the average and the worst over 2 s, the missed flag, the log, the L3+R3 hold.
#include "check.hpp"
#include "frame_stats.hpp"

#include <cmath>
#include <cstring>

using namespace dm;

TEST(nothing_is_read_before_a_frame) {
	FrameStats s;
	CHECK(!s.reading().valid());
	CHECK(s.take_log_line().empty());
}

TEST(a_steady_60_fps_reads_16_7_and_misses_nothing) {
	FrameStats s;
	for (int i = 0; i < 300; i++)
		s.push(16.67f);
	const FrameStats::Reading r = s.reading();
	CHECK(std::fabs(r.average_ms - 16.67f) < 0.01f);
	CHECK(std::fabs(r.worst_ms - 16.67f) < 0.01f);
	CHECK(!r.missed);
	CHECK(r.frames >= 119 && r.frames <= 121);   // 2 s of frames
}

TEST(a_slow_frame_is_the_worst_and_flags_a_miss_for_two_seconds) {
	FrameStats s;
	for (int i = 0; i < 100; i++)
		s.push(16.67f);
	s.push(33.4f);
	FrameStats::Reading r = s.reading();
	CHECK(std::fabs(r.worst_ms - 33.4f) < 0.01f);
	CHECK(r.missed);
	CHECK(r.average_ms > 16.67f);
	// 1.9 s later it is still in the window; after 2 s it is out and the flag clears
	for (int i = 0; i < 110; i++)
		s.push(16.67f);
	CHECK(s.reading().missed);
	for (int i = 0; i < 20; i++)
		s.push(16.67f);
	r = s.reading();
	CHECK(!r.missed);
	CHECK(std::fabs(r.worst_ms - 16.67f) < 0.01f);
}

TEST(a_little_jitter_around_60_hz_is_not_a_miss) {
	FrameStats s;
	for (int i = 0; i < 200; i++)
		s.push(i % 2 ? 16.9f : 16.4f);
	CHECK(!s.reading().missed);
}

TEST(it_logs_once_every_ten_seconds) {
	FrameStats s;
	int lines = 0;
	std::string last;
	for (int i = 0; i < 60 * 35; i++) {   // 35 s at 60 fps
		s.push(16.67f);
		const std::string line = s.take_log_line();
		if (!line.empty()) {
			lines++;
			last = line;
		}
	}
	CHECK(lines == 3);
	CHECK(last.find("frame time") == 0);
	CHECK(last.find("average 16.7 ms") != std::string::npos);
	CHECK(last.find("0 of ") != std::string::npos);
}

TEST(the_log_counts_what_happened_since_the_last_line) {
	FrameStats s;
	for (int i = 0; i < 590; i++)
		s.push(16.67f);
	s.push(50.0f);
	for (int i = 0; i < 20; i++)
		s.push(16.67f);
	const std::string line = s.take_log_line();
	CHECK(!line.empty());
	CHECK(line.find("worst 50.0 ms") != std::string::npos);
	CHECK(line.find("1 of ") != std::string::npos);
	// the next line starts from nothing
	CHECK(s.take_log_line().empty());
}

TEST(clear_forgets_everything) {
	FrameStats s;
	s.push(30.0f);
	s.clear();
	CHECK(!s.reading().valid());
}

TEST(l3_and_r3_held_for_a_second_toggle_once) {
	HoldToggle t;
	int fired = 0;
	for (int i = 0; i < 150; i++)   // 2.5 s held
		if (t.step(true, 1.0f / 60.0f))
			fired++;
	CHECK(fired == 1);
	CHECK(!t.step(false, 1.0f / 60.0f));
	// let go and hold again: it fires again
	for (int i = 0; i < 70; i++)
		if (t.step(true, 1.0f / 60.0f))
			fired++;
	CHECK(fired == 2);
}

TEST(a_short_hold_or_a_release_does_not_toggle) {
	HoldToggle t;
	for (int i = 0; i < 50; i++)
		CHECK(!t.step(true, 1.0f / 60.0f));
	CHECK(t.progress() > 0.8f && t.progress() < 1.0f);
	CHECK(!t.step(false, 1.0f / 60.0f));
	CHECK(t.progress() == 0.0f);
	for (int i = 0; i < 50; i++)   // starts over
		CHECK(!t.step(true, 1.0f / 60.0f));
}

TEST_MAIN()
