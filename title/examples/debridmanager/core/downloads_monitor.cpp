#include "downloads_monitor.hpp"

#include <algorithm>

namespace dm {

std::vector<Event> DownloadsMonitor::observe(const Snapshot &snapshot) {
	if (!snapshot.jobs.has())
		return {};
	if (snapshot.jobs.at_ms == seen_jobs_ && snapshot.streams.at_ms == seen_streams_)
		return {};
	seen_jobs_ = snapshot.jobs.at_ms;
	seen_streams_ = snapshot.streams.at_ms;
	items_ = dl::items_of(snapshot);
	revision_++;
	std::vector<std::pair<std::string, double>> speeds;
	speeds.reserve(items_.size());
	for (const dl::Item &item : items_)
		speeds.emplace_back(item.key, item.running ? static_cast<double>(item.speed) : 0.0);  // only a running transfer has a speed
	history_.record(std::max(snapshot.jobs.at_ms, snapshot.streams.at_ms), speeds);
	return watcher_.observe(items_);
}

} // namespace dm
