// Where the screens get their data: the Snapshot the worker publishes, and a way to hand actions back.
// On the console that is the Worker (WorkerSource); the Mac preview and the tests use FixedSource, whose
// Snapshot is built by hand and may change at set times, so a scene renders the same every run.
#pragma once

#include "worker.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace dm {

class DataSource {
public:
	virtual ~DataSource() = default;
	// The latest immutable snapshot. Never null.
	virtual std::shared_ptr<const Snapshot> snapshot() = 0;
	// Once a frame, with the frame's seconds. Only the scripted source uses it.
	virtual void tick(double dt) {}
	// The clock of the timers that keep the libraries current (core/library_hub.hpp), in milliseconds. The console's is the steady clock; a
	// scripted source's is its ticked time, so a test or a preview scene lets minutes pass in a moment.
	virtual int64_t now_ms() { return steady_ms(); }
	virtual uint64_t submit(Request request) = 0;
	virtual std::vector<ActionResult> take_results() = 0;
	virtual void set_downloads_open(bool open) {}
	// debrid-manager: Task 10b. The Install section, or a finished download's Install button, is on screen (or a finished download is being
	// looked at for its "Ready to install"): GET installs is polled while this is true
	virtual void set_installs_wanted(bool wanted) {}
	virtual void refresh() {}
	// After a failure: look for the service again
	virtual void retry() {}
	// The service accepted its own update and restarts as a newer version: the title must not start its bundled (older) one
	// in the gap
	virtual void service_restarting() {}
};

// The real thing: LoopbackNet and the steady clock under a Worker thread, started here and stopped on destruction.
class WorkerSource : public DataSource {
public:
	WorkerSource();
	~WorkerSource() override;

	std::shared_ptr<const Snapshot> snapshot() override { return worker_.snapshot(); }
	uint64_t submit(Request request) override { return worker_.submit(std::move(request)); }
	std::vector<ActionResult> take_results() override { return worker_.take_results(); }
	void set_downloads_open(bool open) override { worker_.set_downloads_open(open); }
	void set_installs_wanted(bool wanted) override { worker_.set_installs_wanted(wanted); }
	void refresh() override { worker_.refresh(); }
	void retry() override { worker_.retry(); }
	void service_restarting() override { worker_.service_restarting(); }

private:
	LoopbackNet net_;
	SteadyClock clock_;
	Worker worker_;
};

// A scripted source: the snapshot it starts with, and later ones that replace it at set times (seconds
// of ticked time). It records what the screens submit. It answers nothing, unless a responder is set
// (debrid-manager: Task 6): then each request is handed to it, and a reply it gives comes back through
// take_results() after the delay it names, so the library screens render from fixtures and the tests can
// script a provider's answers, a failure or a slow reply.
class FixedSource : public DataSource {
public:
	explicit FixedSource(Snapshot first);

	struct Answer {
		Reply reply;
		double delay = 0.0;  // seconds of ticked time before it is delivered
	};
	// nullopt: no answer, ever (the screen stays in its loading state)
	using Responder = std::function<std::optional<Answer>(const Request &)>;
	FixedSource &respond(Responder responder) {
		responder_ = std::move(responder);
		return *this;
	}

	// From `seconds` of ticked time on, `next` is the snapshot
	FixedSource &at(double seconds, Snapshot next);
	// From `at` seconds of ticked time on, the clock the library's timers read (now_ms) is `by` seconds ahead of the ticked time; the
	// answers still come by ticked time. Minutes pass in a frame: a refresh comes due.
	FixedSource &skip_clock(double at, double by) {
		skips_.push_back({at, by});
		return *this;
	}
	int64_t now_ms() override { return static_cast<int64_t>((time_ + skew_) * 1000.0 + 0.5); }

	std::shared_ptr<const Snapshot> snapshot() override { return current_; }
	void tick(double dt) override;
	uint64_t submit(Request request) override;
	std::vector<ActionResult> take_results() override;
	void set_downloads_open(bool open) override { downloads_open = open; }
	void set_installs_wanted(bool wanted) override { installs_wanted = wanted; }
	void refresh() override { refreshes++; }
	void retry() override { retries++; }
	void service_restarting() override { restarting_notices++; }

	std::vector<Request> submitted;
	bool downloads_open = false;
	bool installs_wanted = false;
	int refreshes = 0;
	int retries = 0;
	int restarting_notices = 0;

private:
	struct Step {
		double at;
		std::shared_ptr<const Snapshot> snapshot;
	};
	std::shared_ptr<const Snapshot> current_;
	std::vector<Step> steps_;
	Responder responder_;
	struct Due {
		double at;
		ActionResult result;
	};
	std::vector<Due> due_;
	double time_ = 0.0;
	double skew_ = 0.0;
	struct Skip {
		double at;
		double by;
	};
	std::vector<Skip> skips_;
	uint64_t next_id_ = 1;
};

} // namespace dm
