#include "downloads_monitor.hpp"

#include <algorithm>

namespace dm {

std::vector<Event> DownloadsMonitor::observe(const Snapshot &snapshot) {
	if (snapshot.service_epoch != epoch_) {
		// The service restarted: the jobs it numbers now are not the ones it numbered before. Forget the speeds, and the state
		// every item was in (so no toast is given, or missed, for a job that only shares a number with an old one).
		epoch_ = snapshot.service_epoch;
		items_.clear();
		history_ = SpeedHistory();
		watcher_ = TransitionWatcher();
		seen_jobs_ = seen_streams_ = 0;
		revision_++;
	}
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
