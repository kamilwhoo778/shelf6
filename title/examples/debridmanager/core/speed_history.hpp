// The last 60 seconds of each transfer's speed, kept from successive jobs answers (GPU-free, host-tested). Each
// answer of GET jobs (and GET streams) is one sample per item, stamped with the time the answer arrived. The
// service reports a speed itself, so nothing is computed between samples and a missed poll cannot create a
// spike: a missing sample is simply absent. A gap of more than kGapMs between two samples breaks the line (it is
// never filled with zeros or stretched); a single missed poll (under that) is joined with a straight line.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace dm {

// One point of a chart: how long before the newest answer it was taken, its speed, and whether the line breaks
// before it (a gap lies between it and the previous point)
struct SparkPoint {
	float age_s = 0.0f;
	double bps = 0.0;
	bool gap_before = false;
};

class SpeedHistory {
public:
	static constexpr int64_t kWindowMs = 60000;
	static constexpr int64_t kGapMs = 2500;   // polls come every 1000 ms while Downloads is open: two missed ones break the line

	// An answer: the speed of each item at time t_ms. An answer no newer than the last one is ignored (returns
	// false). Items that are not in it are forgotten; samples older than the window (and the one that leaves it)
	// are dropped.
	bool record(int64_t t_ms, const std::vector<std::pair<std::string, double>> &speeds);

	// The points of one item inside the window, oldest first, ages counted back from the newest answer. When the
	// sample just before the window is joined to the first one inside it, a point at the window's edge (age 60 s)
	// is interpolated, so the line enters from the left edge. Empty when there is none.
	std::vector<SparkPoint> series(const std::string &key) const;
	// The largest speed in series(key), 0 when empty
	double peak(const std::string &key) const;
	// The newest speed recorded for an item, 0 when none
	double latest(const std::string &key) const;
	size_t samples(const std::string &key) const;
	int64_t newest_ms() const { return newest_; }

private:
	struct Sample {
		int64_t t;
		double bps;
	};
	std::map<std::string, std::vector<Sample>> data_;
	int64_t newest_ = 0;
};

} // namespace dm
