// The background thread that owns every network call of the title. The screens never touch a socket:
// they read an immutable Snapshot (a mutex-guarded shared_ptr swap, so a read never waits on the network)
// and hand actions to submit(); results come back through take_results().
#pragma once

#include "client.hpp"
#include "daemon.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace dm {

// A result of one poll: the last good value, when it arrived, and the latest failure
struct Fetched {
	json::Value value;      // the last good answer (null before the first)
	int64_t at_ms = 0;      // the clock reading when that answer arrived, 0 = never
	std::string error;      // the latest failure, empty after a success
	bool has() const { return at_ms != 0; }
};

// What the jobs list adds up to, so the rail and the status strip need not walk it
struct JobsSummary {
	int total = 0;
	int active = 0;       // transferring or post-processing: starting, downloading, unpacking, moving, and installs that start or run
	int queued = 0;       // waiting for a slot: not active (debrid-manager: Task 7)
	int64_t speed = 0;    // bytes per second over the downloading jobs (and the Stream Installs that report one)
};

// debrid-manager: Task 7. The one definition of "active", used by the strip, the rail's badges and the headers:
// a job that is starting, downloading, unpacking or moving, or a Stream Install that is starting or installing.
// Queued, paused, failed and done are never active.
bool job_is_active(const std::string &state);
bool install_is_active(const std::string &install);
// A downloaded package that the console installs (no ShadowMountPlus): the service has it in GET streams, but it belongs to GET installs
bool stream_is_local(const json::Value &stream);

// What the lists add up to (the Worker keeps it in the Snapshot; the preview's scenes build theirs with it)
JobsSummary summarize_jobs(const json::Value &jobs, const json::Value &streams);

struct Snapshot {
	uint64_t seq = 0;       // grows with each published snapshot
	int64_t at_ms = 0;
	DaemonStatus daemon;
	Fetched status;         // GET status: providers, default folder
	Fetched jobs;           // GET jobs
	Fetched streams;        // GET streams: the Stream Installs (debrid-manager: Task 7, polled with the jobs)
	Fetched space;          // GET space for the download folder
	// debrid-manager: Task 10b. GET installs: what can be installed from the finished downloads. Polled only while something
	// wants it (Worker::set_installs_wanted); `installs_answers` counts the answers since the title started, so a screen can tell
	// a first, provisional answer from a settled one.
	Fetched installs;
	uint32_t installs_answers = 0;
	std::string space_folder;
	JobsSummary summary;
	// Counts the starts of the service that this title has seen (the boot id, or the process id of an older service,
	// changed). The jobs it numbered before are not the jobs it numbers now: what a screen keeps by job number (a
	// confirmation, a toast it was about to give, a speed line) must be dropped when this changes.
	uint32_t service_epoch = 0;
	bool connected() const { return daemon.state == DaemonState::Connected; }
};

struct ActionResult {
	uint64_t id = 0;
	Request request;
	Reply reply;
	int64_t finished_ms = 0;
};

struct WorkerIntervals {
	int probe_idle_ms = 250;      // supervisor ticks while the service is not connected
	int health_ms = 2000;         // health while connected
	int jobs_active_ms = 1000;    // jobs while some are active or the Downloads or Install screen is open
	int jobs_idle_ms = 5000;
	int status_ms = 10000;
	int space_ms = 15000;
	int installs_active_ms = 1000;   // installs while one is starting, queued or running (the service advises 1 s)
	int installs_idle_ms = 3000;     // otherwise, while the Install section or a finished download's Install button is on screen
	int heartbeat_ms = 2000;         // the title-presence request of its own thread (see Worker::set_heartbeat)
};

using TransportFactory = std::function<std::unique_ptr<Transport>(int port)>;

class Worker {
public:
	Worker(Net &net, Clock &clock, SupervisorConfig config, TransportFactory factory, WorkerIntervals intervals = WorkerIntervals());
	~Worker();

	Worker(const Worker &) = delete;
	Worker &operator=(const Worker &) = delete;

	// The thread. step() is public so tests can drive it without one.
	void start();
	void stop();
	bool running() const { return thread_.joinable(); }

	// UI thread: none of these waits on the network
	std::shared_ptr<const Snapshot> snapshot() const;
	uint64_t submit(Request request);        // queued; the result arrives through take_results()
	std::vector<ActionResult> take_results();
	void set_downloads_open(bool open);      // polls jobs and Stream Installs every second while the Downloads or Install screen is open
	void set_space_folder(const std::string &folder); // the folder whose free space is shown (default: the service's)
	// debrid-manager: Task 10b. Polls GET installs while true (every 3 s, every second while an install runs), and asks the service
	// to list the downloads again (POST installs/rescan) when it turns true. Off: no install requests at all.
	void set_installs_wanted(bool wanted);
	void refresh();                          // poll everything again at once
	void retry();                            // after a failure, look for the service again

	// The service must see the title as open for as long as it is: it swaps the title's own files only while no request carrying
	// the title's header comes in. The worker thread can sit in one slow provider call for 20 s, so a thread of its own calls
	// `beat(port)` every heartbeat_ms while the service is connected (the program gives it a plain GET /api/health). Before
	// start(); without one nothing beats (the tests that script the network).
	using Heartbeat = std::function<void(int port)>;
	void set_heartbeat(Heartbeat beat) { heartbeat_ = std::move(beat); }
	// The service is being replaced by a newer one (its own update): do not start the bundled one meanwhile (30 s)
	void service_restarting();

	// One round of work: actions, the supervisor, the polls that are due. Returns the delay in milliseconds
	// until the next round is useful (0 = again at once).
	int step();

private:
	void loop();
	void beat_loop();
	void lane_loop();
	void add_result(ActionResult result);
	void publish();
	void note_boot(const DaemonStatus &status);
	void run_actions(int64_t now);
	static Reply not_running();
	Reply run_one(const Request &request);
	void poll_jobs(int64_t now);
	void poll_status(int64_t now);
	void poll_space(int64_t now);
	void poll_installs(int64_t now);
	Transport *transport();
	void summarize();

	Clock &clock_;
	TransportFactory factory_;
	WorkerIntervals intervals_;
	Supervisor supervisor_;

	// Worker thread only
	Snapshot work_;
	std::unique_ptr<Transport> transport_;
	int transport_port_ = 0;
	int64_t next_tick_ = 0, next_jobs_ = 0, next_status_ = 0, next_space_ = 0, next_installs_ = 0;
	bool installs_rescanned_ = false;   // the rescan of this stretch of wanting has been asked
	bool was_connected_ = false;
	bool dirty_ = true;
	std::string boot_;                   // the service's boot id (or pid) as last seen: a change is a restart

	mutable std::mutex mutex_;  // guards everything below
	std::condition_variable wake_;
	std::shared_ptr<const Snapshot> published_;
	std::deque<std::pair<uint64_t, Request>> queue_;
	std::vector<ActionResult> results_;
	uint64_t next_id_ = 1;
	bool downloads_open_ = false;
	bool installs_wanted_ = false;
	bool refresh_ = false;
	bool retry_ = false;
	std::string space_folder_;
	bool hold_start_ = false;

	std::thread thread_;
	bool stop_ = false;

	Heartbeat heartbeat_;
	std::atomic<int> beat_port_{0};   // where to beat; 0: nowhere (not connected)
	std::thread beat_thread_;
	std::thread lane_thread_;            // the sign-in's requests (lane_loop)
	std::condition_variable lane_wake_;  // with mutex_
	std::deque<std::pair<uint64_t, Request>> lane_queue_; // under mutex_
	std::mutex beat_mutex_;
	std::condition_variable beat_wake_;
	bool beat_stop_ = false;
};

} // namespace dm
