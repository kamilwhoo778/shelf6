// The library's long grid: only the rows on screen are laid out and drawn (the work follows them, not the thousands of items),
// L2 / R2 move by a screenful, and a held direction speeds up after 0.4 s.
#include "check.hpp"
#include "focus_depth.hpp"
#include "grid_nav.hpp"

#include <string>
#include <vector>

using namespace dm;

namespace {
const GridMetrics kGrid{2, 148.0f, 20.0f};
constexpr float kView = 702.0f;     // the grid's height in the library section
constexpr float kMargin = 168.0f * 1.0f;

// What a frame does for a grid of `count` items scrolled to `scroll`: the cells it lays out and draws
int work(int count, float scroll) { return visible_span(count, kGrid, scroll, kView, kMargin).size(); }
} // namespace

TEST(only_the_cells_on_screen_are_laid_out_whatever_the_item_count) {
	const int on_screen = work(50, 0.0f);
	CHECK(on_screen > 0);
	// the same few rows for 50 items, 5,000 and 100,000, at the top, in the middle and at the end
	for (int count : {50, 5000, 100000}) {
		const float end = std::max(0.0f, kGrid.content_height(count) - kView);
		for (float scroll : {0.0f, end / 2.0f, end}) {
			const int n = work(count, scroll);
			CHECK(n <= 2 * 8);   // at most eight rows of two: the four on screen and a margin each side
			CHECK(n <= count);
		}
	}
	CHECK_EQ(work(5000, 2000.0f), work(100000, 2000.0f));
	CHECK(work(5000, 1234.0f) < 5000 / 100);   // under one percent of 5,000 items
	// and the span really is the screen: every visible card is in it, and the cells far off are not
	const float scroll = 84.0f * 168.0f;       // row 84
	const GridSpan s = visible_span(5000, kGrid, scroll, kView, kMargin);
	CHECK(s.contains(84 * 2) && s.contains(84 * 2 + 1) && s.contains(88 * 2));   // rows 84 to 88 are on screen
	CHECK(!s.contains(70 * 2) && !s.contains(100 * 2));
}

TEST(the_span_covers_every_card_that_touches_the_view_and_stops_at_the_ends) {
	// scrolled so that row 3 is half cut at the top: it must be in, row 2 (gone, margin 0) must not
	const GridSpan cut = visible_span(100, kGrid, 3.0f * 168.0f + 74.0f, kView, 0.0f);
	CHECK_EQ(cut.first, 3 * 2);
	// the last row of an odd count is one card
	const GridSpan end = visible_span(7, kGrid, 0.0f, kView, 0.0f);
	CHECK_EQ(end.first, 0);
	CHECK_EQ(end.last, 7);
	CHECK_EQ(visible_span(0, kGrid, 0.0f, kView, kMargin).size(), 0);
	// scrolled past the content (a list that got shorter): nothing, and no crash
	CHECK_EQ(visible_span(10, kGrid, 99999.0f, kView, kMargin).size(), 0);
	// content height: rows of 148 with 20 between
	CHECK(kGrid.content_height(4) == 2 * 148.0f + 20.0f);
	CHECK(kGrid.content_height(5) == 3 * 148.0f + 2 * 20.0f);
}

TEST(the_focus_depth_steps_only_the_window_and_the_rest_reads_as_settled) {
	FocusDepth d(5000);
	CHECK_EQ(d.active(), 5000);   // no window: every item (what the other sections do)
	const GridSpan s = visible_span(5000, kGrid, 2000.0f, kView, kMargin);
	d.window(s.first, s.last);
	CHECK_EQ(d.active(), s.size());
	CHECK(d.active() < 30);       // the work of a frame is the window's
	d.focus(s.first + 3);
	for (int f = 0; f < 120; f++)
		d.update(1.0f / 60.0f, false);
	CHECK(std::fabs(d.scale(s.first + 3) - kFocusScale) < 1e-3f);
	CHECK(std::fabs(d.scale(s.first) - kNeighbourScale) < 1e-3f);
	// outside the window it reads as what it would have settled at, and costs nothing
	CHECK(d.scale(4000) == kNeighbourScale);
	CHECK(d.dim(4000) == kNeighbourDim);
	CHECK(d.scale(0) == kNeighbourScale);
	d.focus(-1);
	CHECK(d.scale(4000) == 1.0f && d.dim(4000) == 0.0f);
	// the window moves down the list: the cards that come in start settled, not mid-spring
	for (int f = 0; f < 120; f++)
		d.update(1.0f / 60.0f, false);
	d.focus(2500);
	const GridSpan far = visible_span(5000, kGrid, 1250.0f * 84.0f, kView, kMargin);
	d.window(far.first, far.last);
	for (int f = 0; f < 120; f++)
		d.update(1.0f / 60.0f, false);
	CHECK(std::fabs(d.scale(2500) - kFocusScale) < 1e-3f);
	CHECK(std::fabs(d.scale(far.first) - kNeighbourScale) < 1e-3f);
	// Reduce motion: still at once
	d.focus(far.first + 1);
	d.update(1.0f / 60.0f, true);
	CHECK(d.scale(far.first + 1) == kFocusScale);
}

TEST(a_grid_with_a_window_behaves_as_before_without_one) {
	FocusDepth a(6), b(6);
	b.window(0, 6);   // the whole list
	a.focus(2);
	b.focus(2);
	for (int f = 0; f < 30; f++) {
		a.update(1.0f / 60.0f, false);
		b.update(1.0f / 60.0f, false);
	}
	for (int i = 0; i < 6; i++)
		CHECK(a.scale(i) == b.scale(i) && a.dim(i) == b.dim(i));
	// growing the list while a window is set keeps working (the pages come in while the user scrolls)
	b.window(0, 4);
	b.resize(5000);
	b.focus(1);
	b.update(1.0f / 60.0f, true);
	CHECK(b.scale(1) == kFocusScale);
	CHECK_EQ(b.active(), 4);
}

TEST(l2_and_r2_jump_a_screenful_of_rows_keeping_the_column) {
	// the view shows 4 whole rows (4 * 148 + 3 * 20 = 652 <= 702; 5 would need 820)
	CHECK_EQ(rows_per_page(kView, kGrid), 4);
	CHECK_EQ(rows_per_page(100.0f, kGrid), 1);   // never none
	const int page = rows_per_page(kView, kGrid);
	// R2 from cell 0 (row 0, left) to row 4, left: cell 8; from cell 9 (right) to cell 17
	CHECK_EQ(move_rows(0, 5000, kGrid, page, 1), 8);
	CHECK_EQ(move_rows(9, 5000, kGrid, page, 1), 17);
	// L2 back
	CHECK_EQ(move_rows(17, 5000, kGrid, page, -1), 9);
	CHECK_EQ(move_rows(3, 5000, kGrid, page, -1), 1);   // near the top: the first row, same column
	// at the end: the last row; a short last row takes its only cell
	CHECK_EQ(move_rows(4990, 5000, kGrid, page, 1), 4998);
	CHECK_EQ(move_rows(4996, 5000, kGrid, page, 1), 4998);   // the last row is 2499 (cells 4998 and 4999): the same column
	CHECK_EQ(move_rows(5, 7, kGrid, page, 1), 6);        // 7 items: the last row holds cell 6 only; from cell 5 (right column) it lands on 6
	CHECK_EQ(move_rows(0, 7, kGrid, page, 1), 6);
	CHECK_EQ(move_rows(6, 7, kGrid, page, 1), 6);        // already there: stays
	CHECK_EQ(move_rows(0, 7, kGrid, page, -1), 0);
	CHECK_EQ(move_rows(0, 0, kGrid, page, 1), 0);        // nothing loaded yet
	// one row (a plain up or down step) moves two cells
	CHECK_EQ(move_rows(10, 5000, kGrid, 1, 1), 12);
	CHECK_EQ(move_rows(10, 5000, kGrid, 1, -1), 8);
}

TEST(a_held_direction_speeds_up_after_four_tenths_of_a_second) {
	HoldRamp ramp;
	CHECK_EQ(ramp.rows(), 1);
	// pressed and held: the first 0.4 s are single rows
	ramp.update(1, 1.0f / 60.0f);
	for (int f = 0; f < 22; f++)   // 0.37 s
		ramp.update(1, 1.0f / 60.0f);
	CHECK_EQ(ramp.rows(), 1);
	for (int f = 0; f < 4; f++)    // past 0.4 s
		ramp.update(1, 1.0f / 60.0f);
	CHECK(ramp.seconds() > 0.4f);
	CHECK_EQ(ramp.rows(), 3);
	for (int f = 0; f < 60; f++)   // past a second
		ramp.update(1, 1.0f / 60.0f);
	CHECK_EQ(ramp.rows(), 8);
	for (int f = 0; f < 70; f++)   // past two
		ramp.update(1, 1.0f / 60.0f);
	CHECK_EQ(ramp.rows(), 20);
	// letting go, or turning round, starts over
	ramp.update(0, 1.0f / 60.0f);
	CHECK_EQ(ramp.rows(), 1);
	for (int f = 0; f < 40; f++)
		ramp.update(1, 1.0f / 60.0f);
	CHECK_EQ(ramp.rows(), 3);
	ramp.update(-1, 1.0f / 60.0f);
	CHECK_EQ(ramp.rows(), 1);
}

TEST(holding_a_direction_or_l2_r2_crosses_thousands_of_items_in_seconds) {
	const int count = 5000;
	const int page = rows_per_page(kView, kGrid);
	// the D-pad held down: the pad repeats every 110 ms after 350 ms (hui InputSettings); each step moves what the ramp says
	{
		HoldRamp ramp;
		int cell = 0;
		float t = 0.0f, next = 0.0f;
		ramp.update(1, 0.0f);
		for (; cell < count - 2 && t < 120.0f; t += 1.0f / 60.0f) {
			ramp.update(1, 1.0f / 60.0f);
			if (t >= next) {
				cell = move_rows(cell, count, kGrid, ramp.rows(), 1);
				next = t < 0.01f ? 0.35f : next + 0.11f;
			}
		}
		CHECK(t < 25.0f);   // one row a step the whole way would take 2,500 rows at 9 a second: 275 s
		CHECK(cell >= count - 2);
	}
	// R2 held: a screenful a step, the steps every 110 ms and then every 50 ms (hui HeldStep), and the ramp multiplies the screenfuls
	{
		HoldRamp ramp;
		int cell = 0, repeats = 0;
		float t = 0.0f, next = 0.0f;
		ramp.update(1, 0.0f);
		for (; cell < count - 2 && t < 120.0f; t += 1.0f / 60.0f) {
			ramp.update(1, 1.0f / 60.0f);
			if (t >= next) {
				cell = move_rows(cell, count, kGrid, page * ramp.rows(), 1);
				next = t < 0.01f ? 0.35f : next + (repeats++ < 6 ? 0.11f : 0.05f);
			}
		}
		CHECK(t < 6.0f);
		CHECK(cell >= count - 2);
	}
}

TEST(the_pad_stays_on_the_same_entry_when_entries_come_in_above_it_or_go) {
	auto keys = [](const std::vector<std::string> &rows) {
		return [&rows](int i) -> const std::string & { return rows[static_cast<size_t>(i)]; };
	};
	std::vector<std::string> rows = {"a", "b", "c", "d", "e", "f", "g", "h"};
	// where it was: nothing to look for, and nothing moved
	Followed f = follow_card(8, 4, "e", keys(rows), kGrid);
	CHECK(f.found && f.cell == 4 && f.shift == 0.0f);
	// three entries came in above: the card is three places later, one row lower (2 -> 3), and a scrolled grid goes down with it
	rows.insert(rows.begin(), {"x", "y", "z"});
	f = follow_card(11, 4, "e", keys(rows), kGrid);
	CHECK(f.found && f.cell == 7 && f.shift == kGrid.pitch());
	// one came in: a new place in the same row of two, no row moved
	rows = {"n", "a", "b", "c", "d", "e"};
	f = follow_card(6, 4, "e", keys(rows), kGrid);
	CHECK(f.found && f.cell == 5 && f.shift == 0.0f);
	// entries above it went (a whole reload): it moves up
	rows = {"e", "f"};
	f = follow_card(2, 4, "e", keys(rows), kGrid);
	CHECK(f.found && f.cell == 0 && f.shift == -2.0f * kGrid.pitch());
	// the entry itself is gone, or there was no key: the pad stays where it is
	f = follow_card(2, 1, "zz", keys(rows), kGrid);
	CHECK(!f.found && f.cell == 1 && f.shift == 0.0f);
	f = follow_card(2, 1, "", keys(rows), kGrid);
	CHECK(!f.found && f.cell == 1 && f.shift == 0.0f);
	f = follow_card(0, 3, "e", keys(rows), kGrid);
	CHECK(!f.found && f.cell == 3);
}

TEST_MAIN()
