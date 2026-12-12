// What the title keeps about transfers between frames, whatever section is on screen: the item list of the latest
// answer, each item's 60 s speed history, and the state-change events that become toasts. The shell calls
// observe() every frame with the current Snapshot; it does its work only when a newer answer of the jobs or
// streams has arrived. GPU-free and host-tested.
#pragma once

#include "downloads.hpp"
#include "speed_history.hpp"
#include "transitions.hpp"

#include <vector>

namespace dm {

class DownloadsMonitor {
public:
	// The events of this answer (none when it is not new, or the first one)
	std::vector<Event> observe(const Snapshot &snapshot);

	const std::vector<dl::Item> &items() const { return items_; }   // the service's order
	const SpeedHistory &history() const { return history_; }
	// 0 until an answer has been read; grows with each new one: a screen restarts its "seconds since the last
	// answer" clock on a change
	uint64_t revision() const { return revision_; }
	// The number of restarts of the service this monitor has gone through (Snapshot::service_epoch): job numbers start again at 1
	// after one, so everything kept by job number was forgotten, and a screen that holds a job's key (a confirmation) must let go
	uint32_t service_epoch() const { return epoch_; }

private:
	std::vector<dl::Item> items_;
	SpeedHistory history_;
	TransitionWatcher watcher_;
	int64_t seen_jobs_ = 0, seen_streams_ = 0;
	uint64_t revision_ = 0;
	uint32_t epoch_ = 0;
};

} // namespace dm
