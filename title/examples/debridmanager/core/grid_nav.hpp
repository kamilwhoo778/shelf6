// The library's long grid: which cells are on screen (the only ones laid out and drawn), how far L2 / R2 jump, and how a held
// up or down speeds up. No GPU and no kit, so the host tests can check that the work follows the rows on screen, not the thousands
// of items behind them.
//
//   const GridMetrics g{2, 148.0f, 20.0f};
//   const GridSpan on_screen = visible_span(count, g, scroll, view_height, margin);
//   for (int i = on_screen.first; i < on_screen.last; i++) draw_card(i);
#pragma once

#include <algorithm>
#include <cmath>
#include <string>

namespace dm {

// A grid of equal cards, row after row, `columns` to a row
struct GridMetrics {
	int columns = 2;
	float card_h = 148.0f;
	float gap = 20.0f;   // between rows
	float pitch() const { return card_h + gap; }
	int rows(int count) const { return count <= 0 ? 0 : (count + columns - 1) / columns; }
	// where the grid's content ends: the last row's bottom
	float content_height(int count) const { return count <= 0 ? 0.0f : static_cast<float>(rows(count)) * pitch() - gap; }
};

// The cells [first, last)
struct GridSpan {
	int first = 0;
	int last = 0;
	int size() const { return last - first; }
	bool contains(int i) const { return i >= first && i < last; }
};

// The cells whose card touches the band from `margin` above the view's top to `margin` below its bottom. `scroll` is how far
// the content is scrolled up (the content's y at the view's top), `view` the view's height.
inline GridSpan visible_span(int count, const GridMetrics &g, float scroll, float view, float margin) {
	if (count <= 0 || g.columns < 1)
		return {};
	const float pitch = g.pitch();
	const float top = scroll - margin, bottom = scroll + view + margin;
	// row r covers [r * pitch, r * pitch + card_h): it touches the band when its bottom is below the band's top and its top above the band's bottom
	const int rows = g.rows(count);
	const int first_row = std::clamp(static_cast<int>(std::floor((top - g.card_h) / pitch)) + 1, 0, rows);
	const int last_row = std::clamp(static_cast<int>(std::ceil(bottom / pitch)), first_row, rows);   // exclusive
	return {first_row * g.columns, std::min(last_row * g.columns, count)};
}

// How many whole rows fit in the view: what L2 / R2 move the cursor by (at least one)
inline int rows_per_page(float view, const GridMetrics &g) {
	return std::max(1, static_cast<int>(std::floor((view + g.gap) / g.pitch())));
}

// Where the cursor goes when it moves `rows` rows down (direction 1) or up (-1): the same column, stopping at the first or the
// last row; a last row that is short takes the cursor to its last cell.
inline int move_rows(int cell, int count, const GridMetrics &g, int rows, int direction) {
	if (count <= 0)
		return 0;
	cell = std::clamp(cell, 0, count - 1);
	const int last_row = (count - 1) / g.columns;
	const int row = std::clamp(cell / g.columns + direction * std::max(rows, 0), 0, last_row);
	return std::min(row * g.columns + cell % g.columns, count - 1);
}

// The card the pad is on, found again after the list changed under it (pages arrived, a refresh put entries above it, a search narrowed
// it): by its key, not by its place, so the pad stays on the same entry. `cell` is where it was; key_at(i) gives the key of cell i, and is
// only asked for when the card is no longer where it was (thousands of cells: no walk through them every frame). `shift` is how far the
// content moved with it, in pixels (rows moved times the pitch, negative when it moved up): a grid that is scrolled follows it, so what the
// user is looking at stays where it is. A card that is gone (or no key) stays at `cell`, found = false.
struct Followed {
	int cell = 0;
	float shift = 0.0f;
	bool found = false;
};
template <class KeyAt>
inline Followed follow_card(int count, int cell, const std::string &key, KeyAt key_at, const GridMetrics &g) {
	Followed out;
	out.cell = cell;
	if (key.empty() || count <= 0 || g.columns < 1)
		return out;
	if (cell >= 0 && cell < count && key_at(cell) == key) {
		out.found = true;
		return out;
	}
	for (int i = 0; i < count; i++)
		if (key_at(i) == key) {
			out.cell = i;
			out.found = true;
			out.shift = static_cast<float>(i / g.columns - std::max(cell, 0) / g.columns) * g.pitch();
			return out;
		}
	return out;
}

// A direction held on the pad: the first steps move one row, and the longer it is held the more rows a step moves (the pad's own
// repeat sets the pace of the steps): three after 0.4 s, eight after a second, twenty after two. Call update() every frame with
// what is held; rows() is for a step taken now. L2 / R2 use it for how many screenfuls a step moves.
class HoldRamp {
public:
	float faster_after = 0.4f;   // seconds held before a step moves three rows
	float fast_after = 1.0f;     // eight
	float fastest_after = 2.0f;  // twenty

	// held: -1 up, 1 down, 0 neither
	void update(int held, float dt) {
		if (held != 0 && held == direction_)
			seconds_ += dt;
		else
			seconds_ = 0.0f;
		direction_ = held;
	}
	int rows() const { return seconds_ < faster_after ? 1 : seconds_ < fast_after ? 3 : seconds_ < fastest_after ? 8 : 20; }
	float seconds() const { return seconds_; }

private:
	int direction_ = 0;
	float seconds_ = 0.0f;
};

} // namespace dm
