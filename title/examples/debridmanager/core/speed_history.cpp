#include "speed_history.hpp"

#include <algorithm>

namespace dm {

bool SpeedHistory::record(int64_t t_ms, const std::vector<std::pair<std::string, double>> &speeds) {
	if (t_ms <= newest_)
		return false;
	newest_ = t_ms;
	std::map<std::string, std::vector<Sample>> next;
	for (const auto &entry : speeds) {
		std::vector<Sample> list;
		auto old = data_.find(entry.first);
		if (old != data_.end())
			list = std::move(old->second);
		list.push_back({t_ms, std::max(0.0, entry.second)});
		// keep one sample beyond the window: it lets the line enter from the left edge
		size_t first = 0;
		while (first + 1 < list.size() && list[first + 1].t <= t_ms - kWindowMs)
			first++;
		list.erase(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(first));
		next[entry.first] = std::move(list);
	}
	data_ = std::move(next);
	return true;
}

std::vector<SparkPoint> SpeedHistory::series(const std::string &key) const {
	std::vector<SparkPoint> out;
	auto it = data_.find(key);
	if (it == data_.end())
		return out;
	const std::vector<Sample> &list = it->second;
	const int64_t edge = newest_ - kWindowMs;
	for (size_t i = 0; i < list.size(); i++) {
		const Sample &s = list[i];
		if (s.t < edge) {
			// the last sample before the window, joined to the first inside it: interpolate onto the edge
			if (i + 1 < list.size() && list[i + 1].t >= edge && list[i + 1].t - s.t <= kGapMs) {
				const Sample &n = list[i + 1];
				const double f = static_cast<double>(edge - s.t) / static_cast<double>(n.t - s.t);
				out.push_back({static_cast<float>(kWindowMs) / 1000.0f, s.bps + (n.bps - s.bps) * f, false});
			}
			continue;
		}
		SparkPoint p;
		p.age_s = static_cast<float>(newest_ - s.t) / 1000.0f;
		p.bps = s.bps;
		p.gap_before = i > 0 && !out.empty() && s.t - list[i - 1].t > kGapMs;
		out.push_back(p);
	}
	return out;
}

double SpeedHistory::peak(const std::string &key) const {
	double best = 0.0;
	for (const SparkPoint &p : series(key))
		best = std::max(best, p.bps);
	return best;
}

double SpeedHistory::latest(const std::string &key) const {
	auto it = data_.find(key);
	return it == data_.end() || it->second.empty() ? 0.0 : it->second.back().bps;
}

size_t SpeedHistory::samples(const std::string &key) const {
	auto it = data_.find(key);
	return it == data_.end() ? 0 : it->second.size();
}

} // namespace dm
