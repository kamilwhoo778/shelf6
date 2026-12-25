#include "worker.hpp"

#include <algorithm>
#include <chrono>

namespace dm {

namespace {
constexpr size_t kMaxResults = 256;
constexpr int64_t kActionSliceMs = 750;   // how long run_actions() goes on before the polls get their turn

} // namespace

bool job_is_active(const std::string &state) {
	return state == "starting" || state == "downloading" || state == "unpacking" || state == "moving";
}

bool install_is_active(const std::string &install) {
	return install == "starting" || install == "installing" || install == "finishing";
}

Worker::Worker(Net &net, Clock &clock, SupervisorConfig config, TransportFactory factory, WorkerIntervals intervals)
    : clock_(clock), factory_(std::move(factory)), intervals_(intervals), supervisor_(net, clock, std::move(config)) {
	published_ = std::make_shared<const Snapshot>(work_);
}

Worker::~Worker() { stop(); }

void Worker::start() {
	if (thread_.joinable())
		return;
	abort_requests(false);
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stop_ = false;
	}
	{
		std::lock_guard<std::mutex> lock(beat_mutex_);
		beat_stop_ = false;
	}
	thread_ = std::thread([this] { loop(); });
	lane_thread_ = std::thread([this] { lane_loop(); });
	if (heartbeat_)
		beat_thread_ = std::thread([this] { beat_loop(); });
}

// Closing the title must not wait for a request in flight (20 s for a provider, 5 minutes for a service update): they
// are all ended at once, and the thread finds the error and the stop flag within a few tens of milliseconds.
void Worker::stop() {
	if (!thread_.joinable() && !beat_thread_.joinable())
		return;
	abort_requests(true);
	{
		std::lock_guard<std::mutex> lock(mutex_);
		stop_ = true;
	}
	wake_.notify_all();
	lane_wake_.notify_all();
	{
		std::lock_guard<std::mutex> lock(beat_mutex_);
		beat_stop_ = true;
	}
	beat_wake_.notify_all();
	if (thread_.joinable())
		thread_.join();
	if (lane_thread_.joinable())
		lane_thread_.join();
	if (beat_thread_.joinable())
		beat_thread_.join();
	abort_requests(false);   // what the program does after this (a new worker, a probe) is not cut short
}

void Worker::beat_loop() {
	while (true) {
		const int port = beat_port_.load();
		if (port > 0 && heartbeat_)
			heartbeat_(port);
		std::unique_lock<std::mutex> lock(beat_mutex_);
		if (beat_stop_)
			return;
		beat_wake_.wait_for(lock, std::chrono::milliseconds(intervals_.heartbeat_ms), [this] { return beat_stop_; });
		if (beat_stop_)
			return;
	}
}

// The sign-in's requests, in their order, on a thread and a connection of their own. The worker thread can sit in a provider's
// slow answer for 20 s, and the card would show no code all that time.
void Worker::lane_loop() {
	std::unique_ptr<Transport> transport;
	int transport_port = 0;
	std::unique_lock<std::mutex> lock(mutex_);
	while (true) {
		lane_wake_.wait(lock, [this] { return stop_ || !lane_queue_.empty(); });
		if (stop_)
			return;
		std::pair<uint64_t, Request> item = std::move(lane_queue_.front());
		lane_queue_.pop_front();
		lock.unlock();
		const int port = beat_port_.load();   // 0 while the service is not connected
		if (port > 0 && (!transport || transport_port != port)) {
			transport = factory_(port);
			transport_port = port;
		}
		ActionResult result;
		result.id = item.first;
		result.reply = port > 0 && transport ? call(*transport, item.second) : not_running();
		result.request = std::move(item.second);
		result.finished_ms = clock_.now_ms();
		lock.lock();
		add_result(std::move(result));
	}
}

// Under mutex_
void Worker::add_result(ActionResult result) {
	results_.push_back(std::move(result));
	if (results_.size() > kMaxResults)
		results_.erase(results_.begin(), results_.begin() + (results_.size() - kMaxResults));
}

void Worker::service_restarting() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		hold_start_ = true;
	}
	wake_.notify_all();
}

// A restart of the service starts its job numbers again at 1: say so once, and let go of what was read before it
void Worker::note_boot(const DaemonStatus &status) {
	if (status.state != DaemonState::Connected)
		return;
	const std::string boot = !status.health.boot_id.empty() ? status.health.boot_id : "pid:" + std::to_string(status.health.pid);
	if (boot == boot_)
		return;
	const bool restarted = !boot_.empty();
	boot_ = boot;
	if (!restarted)
		return;
	work_.service_epoch++;
	work_.jobs = Fetched();
	work_.streams = Fetched();
	work_.installs = Fetched();
	work_.installs_answers = 0;
	work_.summary = JobsSummary();
	next_jobs_ = next_status_ = next_space_ = next_installs_ = 0;
	dirty_ = true;
}

std::shared_ptr<const Snapshot> Worker::snapshot() const {
	std::lock_guard<std::mutex> lock(mutex_);
	return published_;
}

uint64_t Worker::submit(Request request) {
	uint64_t id;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		id = next_id_++;
		// without the threads (a test that steps by hand) everything goes one way
		if (request.own_lane && lane_thread_.joinable())
			lane_queue_.emplace_back(id, std::move(request));
		else
			queue_.emplace_back(id, std::move(request));
	}
	wake_.notify_all();
	lane_wake_.notify_all();
	return id;
}

std::vector<ActionResult> Worker::take_results() {
	std::lock_guard<std::mutex> lock(mutex_);
	std::vector<ActionResult> out;
	out.swap(results_);
	return out;
}

void Worker::set_downloads_open(bool open) {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (downloads_open_ == open)
			return;
		downloads_open_ = open;
		if (open)
			refresh_ = true; // the screen shows fresh numbers at once
	}
	wake_.notify_all();
}

void Worker::set_installs_wanted(bool wanted) {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (installs_wanted_ == wanted)
			return;
		installs_wanted_ = wanted;
	}
	wake_.notify_all();
}

void Worker::set_space_folder(const std::string &folder) {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (space_folder_ == folder)
			return;
		space_folder_ = folder;
		refresh_ = true; // the next round asks again for the new folder
	}
	wake_.notify_all();
}

void Worker::refresh() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		refresh_ = true;
	}
	wake_.notify_all();
}

void Worker::retry() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		retry_ = true;
	}
	wake_.notify_all();
}

void Worker::publish() {
	work_.seq++;
	work_.at_ms = clock_.now_ms();
	auto snap = std::make_shared<const Snapshot>(work_);
	std::lock_guard<std::mutex> lock(mutex_);
	published_ = std::move(snap);
	dirty_ = false;
}

Transport *Worker::transport() {
	int port = work_.daemon.port;
	if (port <= 0)
		return nullptr;
	if (!transport_ || transport_port_ != port) {
		transport_ = factory_(port);
		transport_port_ = port;
	}
	return transport_.get();
}

Reply Worker::not_running() {
	Reply r;
	r.error = "The Debrid Manager service is not running yet";
	r.unreachable = true;
	return r;
}

Reply Worker::run_one(const Request &request) {
	Transport *t = transport();
	return t ? call(*t, request) : not_running();
}

void Worker::run_actions(int64_t now) {
	// debrid-manager: a library of thousands of items asks for page after page, so the queue may not empty for a minute. The polls (the
	// downloads, the service's health) must not wait for that: after kActionSliceMs of actions this returns, and step() polls.
	const int64_t slice_end = clock_.now_ms() + kActionSliceMs;
	(void)now;
	while (true) {
		std::pair<uint64_t, Request> item;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			if (queue_.empty() || stop_)
				return;
			item = std::move(queue_.front());
			queue_.pop_front();
		}
		ActionResult result;
		result.id = item.first;
		result.reply = work_.connected() ? run_one(item.second) : not_running();
		result.request = std::move(item.second);
		result.finished_ms = clock_.now_ms();
		{
			std::lock_guard<std::mutex> lock(mutex_);
			add_result(std::move(result));
		}
		// Whatever the action changed shows in the next poll
		next_jobs_ = 0;
		next_space_ = 0;
		next_installs_ = 0;
		dirty_ = true;
		if (clock_.now_ms() >= slice_end)
			return;
	}
}

bool stream_is_local(const json::Value &stream) { return stream.str("kind") == "file"; }

JobsSummary summarize_jobs(const json::Value &jobs, const json::Value &streams) {
	JobsSummary s;
	for (const json::Value &job : jobs["jobs"].items()) {
		s.total++;
		std::string state = job.str("state");
		if (job_is_active(state))
			s.active++;
		else if (state == "queued")
			s.queued++;
		if (state == "downloading")
			s.speed += static_cast<int64_t>(job.number("speed"));
	}
	// debrid-manager: Task 7. A Stream Install that is starting or installing is an active transfer too, and
	// its measured speed adds to the total
	for (const json::Value &stream : streams["streams"].items()) {
		if (stream_is_local(stream))
			continue;
		if (install_is_active(stream.str("install"))) {
			s.active++;
			if (stream.flag("speed_ok"))
				s.speed += static_cast<int64_t>(stream.number("speed"));
		} else if (stream.str("install") == "waiting") {
			s.queued++;
		}
	}
	return s;
}

void Worker::summarize() {
	work_.summary = summarize_jobs(work_.jobs.value, work_.streams.value);
}

void Worker::poll_jobs(int64_t now) {
	bool open;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		open = downloads_open_;
	}
	if (now < next_jobs_)
		return;
	Reply r = run_one(api::jobs());
	if (r.ok) {
		work_.jobs.value = std::move(r.json);
		work_.jobs.at_ms = now ? now : 1;
		work_.jobs.error.clear();
		summarize();
	} else {
		work_.jobs.error = r.error;
	}
	// debrid-manager: Task 7. Stream Installs come with the jobs, as on the web page (pollJobs). A failed answer keeps
	// the last good list (the page shows none): a blank for one poll would make every install look new afterwards.
	Reply installs = run_one(api::streams());
	if (installs.ok) {
		work_.streams.value = std::move(installs.json);
		work_.streams.at_ms = now ? now : 1;
		work_.streams.error.clear();
		summarize();
	} else {
		work_.streams.error = installs.error;
	}
	bool fast = open || work_.summary.active + work_.summary.queued > 0;
	next_jobs_ = clock_.now_ms() + (fast ? intervals_.jobs_active_ms : intervals_.jobs_idle_ms);
	dirty_ = true;
}

void Worker::poll_status(int64_t now) {
	if (now < next_status_)
		return;
	Reply r = run_one(api::status());
	if (r.ok) {
		work_.status.value = std::move(r.json);
		work_.status.at_ms = now ? now : 1;
		work_.status.error.clear();
	} else {
		work_.status.error = r.error;
	}
	next_status_ = clock_.now_ms() + intervals_.status_ms;
	next_space_ = std::min(next_space_, clock_.now_ms()); // the default folder may have just become known
	dirty_ = true;
}

void Worker::poll_space(int64_t now) {
	if (now < next_space_)
		return;
	std::string folder;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		folder = space_folder_;
	}
	if (folder.empty())
		folder = work_.status.value.str("default_folder");
	if (folder.empty()) {
		next_space_ = clock_.now_ms() + 1000;
		return;
	}
	Reply r = run_one(api::space(folder, 0, 0));
	if (r.ok) {
		work_.space.value = std::move(r.json);
		work_.space.at_ms = now ? now : 1;
		work_.space.error.clear();
	} else {
		work_.space.error = r.error;
	}
	work_.space_folder = folder;
	next_space_ = clock_.now_ms() + intervals_.space_ms;
	dirty_ = true;
}

// debrid-manager: Task 10b. Install state only while something shows it. The first request of a stretch of wanting is
// the rescan (the downloads' installed marks change while the title is away), then the poll.
void Worker::poll_installs(int64_t now) {
	bool wanted;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		wanted = installs_wanted_;
	}
	if (!wanted) {
		installs_rescanned_ = false;
		next_installs_ = 0;
		return;
	}
	if (now < next_installs_)
		return;
	if (!installs_rescanned_) {
		installs_rescanned_ = true;
		run_one(api::installs_rescan());   // its answer does not matter: the next list shows the result
	}
	Reply r = run_one(api::installs());
	if (r.ok) {
		work_.installs.value = std::move(r.json);
		work_.installs.at_ms = now ? now : 1;
		work_.installs.error.clear();
		work_.installs_answers++;
	} else {
		work_.installs.error = r.error;
	}
	// Quick while something is on its way in (or its downloaded files are on their way out), calm otherwise
	const json::Value &doc = work_.installs.value;
	bool busy = doc["queue"]["running"].as_bool() || doc["current"]["active"].as_bool() || doc.integer("installing") > 0;
	if (!busy)
		for (const json::Value &item : doc["items"].items()) {
			const std::string state = item.str("state");
			if (state == "starting" || state == "queued" || state == "installing" || item.flag("deleting")) {
				busy = true;
				break;
			}
		}
	if (!busy)
		for (const json::Value &entry : doc["deletes"].items())
			if (entry.str("state") == "deleting") {   // downloaded files are being deleted on the service: its answer is waited for
				busy = true;
				break;
			}
	next_installs_ = clock_.now_ms() + (busy ? intervals_.installs_active_ms : intervals_.installs_idle_ms);
	dirty_ = true;
}

int Worker::step() {
	bool do_refresh, do_retry;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		do_refresh = refresh_;
		do_retry = retry_;
		refresh_ = retry_ = false;
	}
	bool do_hold;
	{
		std::lock_guard<std::mutex> lock(mutex_);
		do_hold = hold_start_;
		hold_start_ = false;
	}
	int64_t now = clock_.now_ms();
	if (do_hold)
		supervisor_.hold_start();
	if (do_retry)
		supervisor_.retry();
	if (do_refresh) {
		next_jobs_ = next_status_ = next_space_ = next_installs_ = 0;
		dirty_ = true;
	}

	run_actions(now);

	// The supervisor: often while the service is not up, every 2 s once it is
	now = clock_.now_ms();
	if (now >= next_tick_ || do_retry) {
		DaemonStatus before = supervisor_.status();
		supervisor_.tick();
		work_.daemon = supervisor_.status();
		now = clock_.now_ms();
		next_tick_ = now + (supervisor_.state() == DaemonState::Connected ? intervals_.health_ms : intervals_.probe_idle_ms);
		if (supervisor_.transitional())
			next_tick_ = now;
		const DaemonStatus &after = work_.daemon;
		note_boot(after);
		beat_port_.store(after.state == DaemonState::Connected ? after.port : 0);
		if (before.state != after.state || before.port != after.port || before.reason != after.reason ||
		    before.warning != after.warning || before.no_loader != after.no_loader || before.health.version != after.health.version ||
		    before.health.title_seen_ms_ago != after.health.title_seen_ms_ago || before.health.uptime_s != after.health.uptime_s ||
		    before.health.pid != after.health.pid)
			dirty_ = true;
	}

	if (work_.connected()) {
		if (!was_connected_) {
			was_connected_ = true;
			next_jobs_ = next_status_ = next_space_ = 0;
		}
		poll_status(now);
		poll_jobs(now);
		poll_space(now);
		poll_installs(now);
	} else {
		was_connected_ = false;
		installs_rescanned_ = false;
	}

	if (dirty_)
		publish();

	now = clock_.now_ms();
	int64_t next = next_tick_;
	if (work_.connected()) {
		next = std::min(next, next_jobs_);
		next = std::min(next, next_status_);
		next = std::min(next, next_space_);
		bool wanted;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			wanted = installs_wanted_;
		}
		if (wanted)
			next = std::min(next, next_installs_);
	}
	int64_t delay = next - now;
	return delay <= 0 ? 0 : static_cast<int>(std::min<int64_t>(delay, 60000));
}

void Worker::loop() {
	while (true) {
		int delay = step();
		std::unique_lock<std::mutex> lock(mutex_);
		if (stop_)
			return;
		if (delay > 0 && queue_.empty() && !refresh_ && !retry_)
			wake_.wait_for(lock, std::chrono::milliseconds(std::min(delay, 250)));
		if (stop_)
			return;
	}
}

} // namespace dm
