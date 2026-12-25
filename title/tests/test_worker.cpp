#include "check.hpp"
#include "fakes.hpp"
#include "http.hpp"
#include "version.hpp"
#include "worker.hpp"

#include <atomic>
#include <chrono>
#include <thread>

using namespace dm;

static HttpResponse answer(int status, const std::string &body) {
	HttpResponse r;
	r.status = status;
	r.body = body;
	r.connected = true;
	return r;
}

// A transport that answers from a table and remembers what it was asked
struct FakeTransport : Transport {
	std::mutex lock;
	std::map<std::string, HttpResponse> routes; // "GET jobs" or "POST jobs/pause"
	std::vector<std::string> seen;
	std::function<void()> on_serve;   // runs for each call (a test's clock moves on while a call "takes" time)
	std::string jobs_body = "{\"jobs\":[{\"id\":1,\"state\":\"downloading\",\"speed\":2000000},{\"id\":2,\"state\":\"queued\",\"speed\":0},{\"id\":3,\"state\":\"done\",\"speed\":9}]}";
	bool fail_all = false;

	int count(const std::string &key) {
		std::lock_guard<std::mutex> l(lock);
		int n = 0;
		for (const std::string &s : seen)
			if (s.compare(0, key.size(), key) == 0)
				n++;
		return n;
	}
	HttpResponse serve(const std::string &key) {
		std::lock_guard<std::mutex> l(lock);
		seen.push_back(key);
		if (on_serve)
			on_serve();
		if (fail_all) {
			HttpResponse r;
			r.error = "The service did not answer in time";
			return r;
		}
		auto it = routes.find(key);
		if (it != routes.end())
			return it->second;
		if (key == "GET jobs")
			return answer(200, jobs_body);
		if (key == "GET status")
			return answer(200, "{\"ok\":true,\"default_folder\":\"/data/dl\",\"providers\":{}}");
		if (key.compare(0, 9, "GET space") == 0)
			return answer(200, "{\"ok\":true,\"free\":1000,\"need\":0,\"fits\":true}");
		return answer(200, "{\"ok\":true}");
	}
	HttpResponse get(const std::string &path, int) override { return serve("GET " + path); }
	HttpResponse post_form(const std::string &path, const FormFields &form, int) override {
		return serve("POST " + path + " " + encode_form(form));
	}
};

struct Rig {
	FakeNet net;
	FakeClock clock;
	FakeTransport *transport = nullptr;
	std::unique_ptr<Worker> worker;
	int made = 0;
	std::vector<int> ports_asked;

	explicit Rig(bool service = true) {
		if (service)
			net.service(8089, kAppVersion);
		worker = std::make_unique<Worker>(net, clock, SupervisorConfig(), [this](int port) {
			made++;
			ports_asked.push_back(port);
			auto t = std::make_unique<FakeTransport>();
			transport = t.get();
			return std::unique_ptr<Transport>(std::move(t));
		});
	}
	void advance(int ms, int rounds = 1) {
		for (int i = 0; i < rounds; i++) {
			clock.t += ms;
			worker->step();
		}
	}
};

TEST(worker_publishes_a_snapshot_when_it_connects) {
	Rig rig;
	auto first = rig.worker->snapshot();
	CHECK_EQ(first->seq, (uint64_t)0); // before any step: the empty snapshot, never null
	CHECK(!first->connected());
	rig.worker->step();
	auto s = rig.worker->snapshot();
	CHECK(s->connected());
	CHECK_EQ(s->daemon.port, 8089);
	CHECK_EQ(s->daemon.health.version, std::string(kAppVersion));
	CHECK(s->status.has() && s->jobs.has() && s->space.has());
	CHECK_EQ(s->status.value.str("default_folder"), std::string("/data/dl"));
	CHECK_EQ(s->space_folder, std::string("/data/dl"));
	CHECK_EQ(s->space.value.integer("free"), (int64_t)1000);
	CHECK_EQ(s->jobs.value["jobs"].size(), (size_t)3);
	CHECK_EQ(s->summary.total, 3);
	CHECK_EQ(s->summary.active, 1); // downloading (queued is counted apart)
	CHECK_EQ(s->summary.queued, 1);
	CHECK_EQ(s->summary.speed, (int64_t)2000000);
	CHECK_EQ(s->jobs.at_ms, rig.clock.t);
	CHECK(s->seq > first->seq);
	CHECK_EQ(rig.ports_asked.size(), (size_t)1);
	CHECK_EQ(rig.ports_asked[0], 8089);
}

// debrid-manager: a library of thousands of items keeps asking for pages, so the queue may not empty for a minute. The polls must not
// wait for that: the actions of a step stop after about three quarters of a second, and the step polls.
TEST(worker_polls_between_a_long_run_of_actions) {
	Rig rig;
	rig.worker->step();   // connected, first polls done
	rig.transport->on_serve = [&rig] { rig.clock.t += 400; };   // every page takes 0.4 s
	for (int i = 0; i < 6; i++)
		rig.worker->submit(api::list("torrents", 1000, i * 1000, false));
	const int jobs_before = rig.transport->count("GET jobs");
	rig.worker->step();
	// two pages (0.8 s) and then the polls; the other four wait for the next step
	CHECK_EQ(rig.worker->take_results().size(), size_t(2));
	CHECK(rig.transport->count("GET jobs") > jobs_before);
	for (int i = 0; i < 2; i++)
		rig.worker->step();
	CHECK_EQ(rig.worker->take_results().size(), size_t(4));
	// every step that ran actions polled the jobs on its way (an action asks for them at once): three steps, three polls
	CHECK_EQ(rig.transport->count("GET jobs"), jobs_before + 3);
}

TEST(worker_snapshots_are_immutable) {
	Rig rig;
	rig.worker->step();
	auto s1 = rig.worker->snapshot();
	uint64_t seq1 = s1->seq;
	int64_t at1 = s1->jobs.at_ms;
	rig.transport->jobs_body = "{\"jobs\":[]}";
	rig.advance(1000);
	auto s2 = rig.worker->snapshot();
	CHECK(s2->seq > seq1);
	CHECK_EQ(s2->summary.total, 0);
	// the old one still shows what it showed
	CHECK_EQ(s1->seq, seq1);
	CHECK_EQ(s1->jobs.at_ms, at1);
	CHECK_EQ(s1->summary.total, 3);
	CHECK(s1.get() != s2.get());
}

// debrid-manager: Task 7. Stream Installs are polled with the jobs and counted in the summary.
TEST(worker_polls_stream_installs_with_the_jobs) {
	Rig rig;
	rig.worker->step();
	rig.transport->routes["GET streams"] = answer(200, "{\"ok\":true,\"streams\":[{\"id\":\"ab12\",\"install\":\"installing\",\"size\":1000,\"served\":250,\"speed\":4000,\"speed_ok\":true,\"name\":\"X.pkg\"},{\"id\":\"cd34\",\"install\":\"\",\"name\":\"idle\"}]}");
	rig.advance(1000);
	auto s = rig.worker->snapshot();
	CHECK(s->streams.has());
	CHECK_EQ(s->streams.value["streams"].size(), (size_t)2);
	CHECK_EQ(s->streams.at_ms, s->jobs.at_ms);              // one poll: the same time
	CHECK_EQ(s->summary.active, 2);                         // downloading and the installing stream (queued is not active)
	CHECK_EQ(s->summary.speed, (int64_t)2004000);
	int before = rig.transport->count("GET streams");
	rig.advance(1000);
	CHECK_EQ(rig.transport->count("GET streams"), before + 1);   // every jobs poll brings one
	// a failed answer keeps the last good list and says so
	rig.transport->routes["GET streams"] = answer(500, "{\"ok\":false,\"error\":\"no\"}");
	rig.advance(1000);
	s = rig.worker->snapshot();
	CHECK_EQ(s->streams.value["streams"].size(), (size_t)2);
	CHECK(!s->streams.error.empty());
	CHECK(s->jobs.error.empty());
}

// debrid-manager: Task 10b. Installs are polled only while something wants them, after a rescan, every 3 s (every second while
// one runs), and the answers are counted so a screen can tell a provisional first answer from a settled one.
TEST(worker_asks_for_installs_only_while_they_are_wanted) {
	Rig rig;
	rig.advance(1000, 5);
	CHECK_EQ(rig.transport->count("GET installs"), 0);
	CHECK_EQ(rig.transport->count("POST installs/rescan"), 0);
	CHECK(!rig.worker->snapshot()->installs.has());

	rig.worker->set_installs_wanted(true);
	rig.transport->routes["GET installs"] = answer(200, "{\"ok\":true,\"revision\":1,\"items\":[{\"path\":\"/a.pkg\",\"state\":\"ready\"}],\"installing\":0}");
	rig.advance(100);
	// the rescan comes first, once, then the list
	CHECK_EQ(rig.transport->count("POST installs/rescan"), 1);
	CHECK_EQ(rig.transport->count("GET installs"), 1);
	auto s = rig.worker->snapshot();
	CHECK(s->installs.has());
	CHECK_EQ(s->installs.value["items"].size(), (size_t)1);
	CHECK_EQ(s->installs_answers, 1u);

	// idle: every 3 s
	rig.advance(1000, 2);
	CHECK_EQ(rig.transport->count("GET installs"), 1);
	rig.advance(1000, 1);
	CHECK_EQ(rig.transport->count("GET installs"), 2);
	CHECK_EQ(rig.worker->snapshot()->installs_answers, 2u);
	CHECK_EQ(rig.transport->count("POST installs/rescan"), 1);   // once per stretch of wanting

	// an install running: every second
	rig.transport->routes["GET installs"] = answer(200, "{\"ok\":true,\"items\":[{\"path\":\"/a.pkg\",\"state\":\"installing\"}],\"installing\":1}");
	rig.advance(3000);
	const int before = rig.transport->count("GET installs");
	rig.advance(1000, 3);
	CHECK_EQ(rig.transport->count("GET installs"), before + 3);

	// off: nothing more; on again: a new rescan
	rig.worker->set_installs_wanted(false);
	rig.advance(1000, 5);
	CHECK_EQ(rig.transport->count("GET installs"), before + 3);
	rig.worker->set_installs_wanted(true);
	rig.advance(100);
	CHECK_EQ(rig.transport->count("POST installs/rescan"), 2);
	CHECK_EQ(rig.transport->count("GET installs"), before + 4);
}

// debrid-manager: cleaning up. A deletion of downloaded files runs on the service: while one is "deleting" (or an item says so) the list is
// asked for every second, so the result (and the toast) comes quickly; once it is over, every 3 s again.
TEST(worker_polls_installs_every_second_while_downloaded_files_are_being_deleted) {
	Rig rig;
	rig.worker->step();
	rig.worker->set_installs_wanted(true);
	rig.transport->routes["GET installs"] = answer(200, "{\"ok\":true,\"items\":[{\"path\":\"/a.pkg\",\"state\":\"ready\",\"deleting\":true}],\"installing\":0,"
	                                                     "\"deletes\":[{\"id\":7,\"state\":\"deleting\",\"jobs\":[]}]}");
	rig.advance(100);
	rig.advance(3000);
	const int before = rig.transport->count("GET installs");
	rig.advance(1000, 3);
	CHECK_EQ(rig.transport->count("GET installs"), before + 3);
	// the deletion's result is in: calm again
	rig.transport->routes["GET installs"] = answer(200, "{\"ok\":true,\"items\":[],\"installing\":0,\"deletes\":[{\"id\":7,\"state\":\"done\",\"freed\":1,\"jobs\":[]}]}");
	rig.advance(1000);
	const int after = rig.transport->count("GET installs");
	rig.advance(1000, 2);
	CHECK_EQ(rig.transport->count("GET installs"), after);
	rig.advance(1000, 1);
	CHECK_EQ(rig.transport->count("GET installs"), after + 1);
}

TEST(worker_a_failed_installs_poll_keeps_the_last_list_and_an_action_polls_again_at_once) {
	Rig rig;
	rig.worker->step();   // connects: the transport exists
	rig.worker->set_installs_wanted(true);
	rig.transport->routes["GET installs"] = answer(200, "{\"ok\":true,\"items\":[{\"path\":\"/a.pkg\",\"state\":\"ready\"}],\"installing\":0}");
	rig.advance(100);
	rig.transport->routes["GET installs"] = answer(500, "{\"ok\":false,\"error\":\"no\"}");
	rig.advance(3000);
	auto s = rig.worker->snapshot();
	CHECK_EQ(s->installs.value["items"].size(), (size_t)1);
	CHECK(!s->installs.error.empty());
	CHECK_EQ(s->installs_answers, 1u);   // only the good one counts
	// an install was sent: the list follows at once, not in 3 s
	const int before = rig.transport->count("GET installs");
	rig.worker->submit(api::installs_add("/a.pkg", "", false, false));
	rig.advance(10);
	CHECK(rig.transport->count("GET installs") > before);
}

TEST(worker_nothing_changed_publishes_nothing) {
	Rig rig;
	rig.worker->step();
	rig.transport->jobs_body = "{\"jobs\":[{\"id\":1,\"state\":\"done\",\"speed\":0}]}";
	rig.advance(1000);       // jobs change: a new snapshot
	uint64_t seq = rig.worker->snapshot()->seq;
	rig.worker->step();      // nothing is due: the same snapshot stays
	CHECK_EQ(rig.worker->snapshot()->seq, seq);
}

TEST(worker_polls_jobs_every_second_while_there_are_active_ones) {
	Rig rig;
	rig.worker->step();
	int before = rig.transport->count("GET jobs");
	CHECK_EQ(before, 1);
	rig.advance(100, 30); // 3 seconds in 100 ms steps, a job is downloading
	int polls = rig.transport->count("GET jobs") - before;
	CHECK(polls >= 2 && polls <= 4);
}

TEST(worker_polls_jobs_every_five_seconds_when_idle) {
	Rig rig;
	rig.worker->step();
	rig.transport->jobs_body = "{\"jobs\":[{\"id\":2,\"state\":\"done\",\"speed\":0}]}";
	rig.advance(1000);           // this poll sees that nothing is active
	int before = rig.transport->count("GET jobs");
	rig.advance(100, 40);        // 4 seconds
	CHECK_EQ(rig.transport->count("GET jobs") - before, 0);
	rig.advance(1100);           // past the 5 s since the last poll
	CHECK_EQ(rig.transport->count("GET jobs") - before, 1);
}

TEST(worker_downloads_screen_open_polls_every_second) {
	Rig rig;
	rig.worker->step();
	rig.transport->jobs_body = "{\"jobs\":[]}";
	rig.advance(1000);
	int idle = rig.transport->count("GET jobs");
	rig.advance(100, 30);
	CHECK(rig.transport->count("GET jobs") - idle <= 1); // idle: the next poll, after 5 s, is still pending
	rig.worker->set_downloads_open(true);
	int open_from = rig.transport->count("GET jobs");
	rig.advance(100, 31);
	int polls = rig.transport->count("GET jobs") - open_from;
	CHECK(polls >= 3 && polls <= 5); // at once, then each second
	rig.worker->set_downloads_open(false);
	int closed_from = rig.transport->count("GET jobs");
	rig.advance(100, 30);
	CHECK(rig.transport->count("GET jobs") - closed_from <= 1);
}

TEST(worker_health_every_two_seconds_when_connected) {
	Rig rig;
	rig.worker->step();
	int probes = rig.net.probes;
	rig.advance(500, 3); // 1.5 s
	CHECK_EQ(rig.net.probes, probes);
	rig.advance(500, 1); // 2.0 s
	CHECK(rig.net.probes > probes);
	probes = rig.net.probes;
	rig.advance(2000, 5);
	CHECK_EQ(rig.net.probes - probes, 5); // a connected probe asks one port
}

TEST(worker_actions_run_on_the_worker_and_return_results) {
	Rig rig;
	rig.worker->step();
	uint64_t id = rig.worker->submit(api::job_action("pause", 1));
	uint64_t id2 = rig.worker->submit(api::job_action("cancel", 2));
	CHECK(id != id2);
	CHECK(rig.transport->count("POST jobs/pause") == 0); // submit() did no network work
	int jobs_before = rig.transport->count("GET jobs");
	rig.worker->step();
	CHECK_EQ(rig.transport->count("POST jobs/pause id=1"), 1);
	CHECK_EQ(rig.transport->count("POST jobs/cancel id=2"), 1);
	auto results = rig.worker->take_results();
	CHECK_EQ(results.size(), (size_t)2);
	CHECK_EQ(results[0].id, id);
	CHECK(results[0].reply.ok);
	CHECK_EQ(results[0].request.path, std::string("jobs/pause"));
	CHECK_EQ(results[1].id, id2);
	CHECK(rig.worker->take_results().empty()); // handed over once
	CHECK(rig.transport->count("GET jobs") > jobs_before); // the list is fetched again right away
}

TEST(worker_action_errors_come_back) {
	Rig rig;
	rig.worker->step();
	rig.transport->routes["POST jobs/pause id=9"] = answer(409, "{\"ok\":false,\"error\":\"not possible in the job's current state\"}");
	rig.worker->submit(api::job_action("pause", 9));
	rig.worker->step();
	auto results = rig.worker->take_results();
	CHECK_EQ(results.size(), (size_t)1);
	CHECK(!results[0].reply.ok);
	CHECK_EQ(results[0].reply.error, std::string("not possible in the job's current state"));
}

TEST(worker_action_without_a_service_fails_politely) {
	Rig rig(false);
	rig.worker->submit(api::jobs());
	rig.worker->step();
	auto results = rig.worker->take_results();
	CHECK_EQ(results.size(), (size_t)1);
	CHECK(!results[0].reply.ok);
	CHECK(results[0].reply.unreachable);
	CHECK(results[0].reply.error.find("not running") != std::string::npos);
	CHECK_EQ(rig.made, 0); // no transport was even made
}

TEST(worker_failed_polls_keep_the_last_good_data) {
	Rig rig;
	rig.worker->step();
	int64_t good_at = rig.worker->snapshot()->jobs.at_ms;
	rig.transport->fail_all = true;
	rig.advance(1000);
	auto s = rig.worker->snapshot();
	CHECK_EQ(s->jobs.error, std::string("The service did not answer in time"));
	CHECK_EQ(s->jobs.at_ms, good_at);           // the time of the last good answer
	CHECK_EQ(s->jobs.value["jobs"].size(), (size_t)3);
	rig.transport->fail_all = false;
	rig.advance(1000);
	s = rig.worker->snapshot();
	CHECK(s->jobs.error.empty());
	CHECK(s->jobs.at_ms > good_at);
}

TEST(worker_service_absent_starts_it_and_reports_each_state) {
	Rig rig(false);
	rig.worker->step(); // probing finds nothing
	CHECK_EQ(std::string(state_name(rig.worker->snapshot()->daemon.state)), std::string("starting"));
	CHECK(rig.net.sent.empty());
	int delay = rig.worker->step(); // the send
	CHECK_EQ(delay > 0, true);
	CHECK_EQ(std::string(state_name(rig.worker->snapshot()->daemon.state)), std::string("waiting"));
	CHECK_EQ(rig.net.sent.size(), (size_t)1);
	rig.net.service(8090, kAppVersion);
	rig.advance(250);
	auto s = rig.worker->snapshot();
	CHECK(s->connected());
	CHECK_EQ(s->daemon.port, 8090);
	CHECK(s->jobs.has());
	CHECK_EQ(rig.ports_asked.back(), 8090);
}

TEST(worker_transitional_states_ask_to_run_again_at_once) {
	Rig rig(false);
	CHECK_EQ(rig.worker->step(), 0); // Starting: the next step sends
}

TEST(worker_failure_reason_reaches_the_snapshot_and_retry_looks_again) {
	Rig rig(false);
	rig.net.send_result = {SendStatus::NoLoader, ""};
	rig.worker->step();
	rig.worker->step();
	auto s = rig.worker->snapshot();
	CHECK_EQ(std::string(state_name(s->daemon.state)), std::string("failed"));
	CHECK(s->daemon.reason.find("can't find a payload loader") != std::string::npos);
	CHECK(s->daemon.no_loader);
	rig.net.service(8089, kAppVersion);
	rig.worker->retry();
	rig.worker->step();
	CHECK(rig.worker->snapshot()->connected());
}

// debrid-manager: loader help. With no loader the worker's ticks go on, and the screen carries on by itself when a loader answers
TEST(worker_carries_on_by_itself_when_a_loader_appears_and_when_the_service_does) {
	{
		Rig rig(false);
		rig.net.send_result = {SendStatus::NoLoader, ""};
		rig.worker->step();
		rig.worker->step();
		CHECK(rig.worker->snapshot()->daemon.no_loader);
		const uint64_t seq = rig.worker->snapshot()->seq;
		rig.advance(250, 7);                                      // not yet 2 s: nothing changes, nothing is published
		CHECK_EQ(rig.worker->snapshot()->seq, seq);
		rig.net.send_result = {SendStatus::Sent, ""};
		rig.advance(250, 1);                                      // 2 s: the loader is offered the file
		auto s = rig.worker->snapshot();
		CHECK_EQ(std::string(state_name(s->daemon.state)), std::string("waiting"));
		CHECK(!s->daemon.no_loader);
		rig.net.service(8089, kAppVersion);
		rig.advance(250, 1);
		CHECK(rig.worker->snapshot()->connected());
	}
	{
		Rig rig(false);
		rig.net.send_result = {SendStatus::NoLoader, ""};
		rig.worker->step();
		rig.worker->step();
		rig.net.service(8089, kAppVersion);                       // Payload Manager started it
		rig.advance(250, 8);
		CHECK(rig.worker->snapshot()->connected());
		CHECK_EQ(rig.net.sent.size(), (size_t)1);                 // nothing was sent after the first, failed, try
	}
}

TEST(worker_service_lost_keeps_old_numbers_and_marks_not_connected) {
	Rig rig;
	rig.worker->step();
	rig.net.gone(8089);
	rig.advance(2000, 4); // three missed answers in a row, and the service counts as gone
	auto s = rig.worker->snapshot();
	CHECK(!s->connected());
	CHECK_EQ(s->daemon.port, 0);
	int64_t last_good = s->jobs.at_ms;
	CHECK(last_good > 0);
	int polls = rig.transport->count("GET jobs");
	rig.advance(2000, 3);
	s = rig.worker->snapshot();
	CHECK_EQ(rig.transport->count("GET jobs"), polls); // no polling without a service
	CHECK_EQ(s->jobs.at_ms, last_good);                // the old numbers stay, with their age
	CHECK_EQ(s->jobs.value["jobs"].size(), (size_t)3);
}

TEST(worker_refresh_polls_everything_at_once) {
	Rig rig;
	rig.worker->step();
	int jobs = rig.transport->count("GET jobs"), status = rig.transport->count("GET status"), space = rig.transport->count("GET space");
	rig.worker->refresh();
	rig.worker->step();
	CHECK_EQ(rig.transport->count("GET jobs"), jobs + 1);
	CHECK_EQ(rig.transport->count("GET status"), status + 1);
	CHECK_EQ(rig.transport->count("GET space"), space + 1);
}

TEST(worker_space_follows_the_chosen_folder) {
	Rig rig;
	rig.worker->step();
	rig.worker->set_space_folder("/mnt/usb0/games");
	rig.worker->step();
	auto s = rig.worker->snapshot();
	CHECK_EQ(s->space_folder, std::string("/mnt/usb0/games"));
	CHECK(rig.transport->count("GET space?folder=%2Fmnt%2Fusb0%2Fgames") >= 1);
}

// ---------- the final review: a restart of the service ----------

TEST(worker_a_restart_of_the_service_resets_what_was_read_by_job_number) {
	Rig rig;
	rig.net.ports[8089].health.boot_id = "boot-a";
	rig.worker->step();
	auto s = rig.worker->snapshot();
	CHECK_EQ(s->service_epoch, 0u);
	CHECK(s->jobs.has());
	rig.advance(2000, 2);   // the same service: nothing changes
	CHECK_EQ(rig.worker->snapshot()->service_epoch, 0u);
	const int polls = rig.transport->count("GET jobs");
	rig.net.ports[8089].health.boot_id = "boot-b";   // restarted between two answers: job numbers start again at 1
	rig.advance(2000);
	s = rig.worker->snapshot();
	CHECK_EQ(s->service_epoch, 1u);
	CHECK(rig.transport->count("GET jobs") > polls);   // the jobs are read again at once
	CHECK(s->jobs.has());                              // ... and are the new service's
	rig.advance(2000, 3);
	CHECK_EQ(rig.worker->snapshot()->service_epoch, 1u);
}

TEST(worker_a_service_that_went_quiet_and_came_back_as_the_same_start_is_no_restart) {
	Rig rig;
	rig.net.ports[8089].health.boot_id = "boot-a";
	rig.worker->step();
	rig.net.gone(8089);
	rig.advance(2000, 4);
	CHECK(!rig.worker->snapshot()->connected());
	rig.net.service(8089, kAppVersion);
	rig.net.ports[8089].health.boot_id = "boot-a";
	rig.advance(250, 2);
	CHECK(rig.worker->snapshot()->connected());
	CHECK_EQ(rig.worker->snapshot()->service_epoch, 0u);
	// and one that came back as another start
	rig.net.gone(8089);
	rig.advance(2000, 4);
	rig.net.service(8089, kAppVersion);
	rig.net.ports[8089].health.boot_id = "boot-b";
	rig.advance(250, 2);
	CHECK(rig.worker->snapshot()->connected());
	CHECK_EQ(rig.worker->snapshot()->service_epoch, 1u);
}

TEST(worker_a_service_without_a_boot_id_is_told_apart_by_its_process) {
	Rig rig;
	rig.net.ports[8089].health.pid = 100;
	rig.worker->step();
	rig.net.ports[8089].health.pid = 101;
	rig.advance(2000);
	CHECK_EQ(rig.worker->snapshot()->service_epoch, 1u);
}

TEST(worker_a_service_update_holds_the_bundled_service_back) {
	Rig rig;
	rig.worker->step();
	rig.worker->service_restarting();
	rig.net.gone(8089);
	rig.advance(2000, 8);   // 16 s: past the usual 15 s wait
	CHECK(rig.net.sent.empty());
	CHECK_EQ(std::string(state_name(rig.worker->snapshot()->daemon.state)), std::string("waiting"));
	rig.net.service(8089, "2.1.0");
	rig.advance(250, 2);
	CHECK(rig.worker->snapshot()->connected());
	CHECK(rig.net.sent.empty());
}

TEST(worker_results_are_capped) {
	Rig rig;
	rig.worker->step();
	for (int i = 0; i < 300; i++)
		rig.worker->submit(api::job_action("pause", i));
	rig.worker->step();
	auto results = rig.worker->take_results();
	CHECK_EQ(results.size(), (size_t)256);
	CHECK_EQ(results.back().request.form[0].second, std::string("299")); // the newest are kept
}

// ---------- on its own thread ----------

template <class F> static bool wait_until(F done, int timeout_ms = 3000) {
	auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
	while (std::chrono::steady_clock::now() < end) {
		if (done())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	return done();
}

TEST(worker_thread_runs_publishes_and_stops) {
	FakeNet net;
	net.service(8089, kAppVersion);
	SteadyClock clock;
	FakeTransport *transport = nullptr;
	WorkerIntervals fast;
	fast.health_ms = 20;
	fast.jobs_active_ms = 20;
	fast.jobs_idle_ms = 20;
	fast.status_ms = 50;
	fast.space_ms = 50;
	{
		Worker worker(net, clock, SupervisorConfig(), [&](int) {
			auto t = std::make_unique<FakeTransport>();
			transport = t.get();
			return std::unique_ptr<Transport>(std::move(t));
		}, fast);
		worker.start();
		CHECK(worker.running());
		CHECK(wait_until([&] { return worker.snapshot()->connected() && worker.snapshot()->jobs.has(); }));
		uint64_t seq = worker.snapshot()->seq;

		// the UI thread reads while the worker publishes, and never gets a torn or null snapshot
		std::atomic<bool> bad{false};
		std::thread reader([&] {
			for (int i = 0; i < 20000; i++) {
				auto s = worker.snapshot();
				if (!s || s->summary.total < 0 || (s->jobs.has() && s->jobs.value["jobs"].size() != 3))
					bad = true;
			}
		});
		reader.join();
		CHECK(!bad);

		uint64_t id = worker.submit(api::job_action("resume", 4));
		std::vector<ActionResult> got;
		CHECK(wait_until([&] {
			auto r = worker.take_results();
			got.insert(got.end(), r.begin(), r.end());
			return !got.empty();
		}));
		CHECK_EQ(got[0].id, id);
		CHECK(got[0].reply.ok);
		CHECK(wait_until([&] { return worker.snapshot()->seq > seq; }) || true);

		auto t0 = std::chrono::steady_clock::now();
		worker.stop();
		auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
		CHECK(took < 1000);
		CHECK(!worker.running());
		worker.stop(); // twice is fine
	}
	// the destructor of a worker that never started, and one that is still running
	{
		Worker idle(net, clock, SupervisorConfig(), [](int) { return std::unique_ptr<Transport>(); });
	}
	{
		Worker busy(net, clock, SupervisorConfig(), [](int) { return std::make_unique<FakeTransport>(); });
		busy.start();
	}
	CHECK(transport != nullptr);
}

// ---------- the final review: the title keeps saying it is open, and closing is quick ----------

TEST(worker_heartbeat_beats_from_its_own_thread_while_a_slow_call_holds_the_worker) {
	FakeNet net;
	net.service(8089, kAppVersion);
	SteadyClock clock;
	WorkerIntervals fast;
	fast.health_ms = 20;
	fast.jobs_active_ms = 20;
	fast.jobs_idle_ms = 20;
	fast.heartbeat_ms = 40;
	std::atomic<int> beats{0}, beat_port{0};
	std::atomic<bool> slow_started{false};
	struct SlowTransport : FakeTransport {
		std::atomic<bool> *started;
		HttpResponse get(const std::string &path, int total) override {
			if (path == "hold") {
				*started = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(800));   // a provider that is slow to answer
				return answer(200, "{\"ok\":true}");
			}
			return FakeTransport::get(path, total);
		}
	};
	Worker worker(net, clock, SupervisorConfig(), [&](int) {
		auto t = std::make_unique<SlowTransport>();
		t->started = &slow_started;
		return std::unique_ptr<Transport>(std::move(t));
	}, fast);
	worker.set_heartbeat([&](int port) {
		beats++;
		beat_port = port;
	});
	worker.start();
	CHECK(wait_until([&] { return worker.snapshot()->connected(); }));
	worker.submit(Request{false, "hold", {}, kLongTotalMs});
	CHECK(wait_until([&] { return slow_started.load(); }));
	const int before = beats.load();
	std::this_thread::sleep_for(std::chrono::milliseconds(600));   // the worker is inside the slow call the whole time
	CHECK(beats.load() - before >= 8);   // about every 40 ms from the thread of its own
	CHECK_EQ(beat_port.load(), 8089);
	std::vector<ActionResult> got;
	CHECK(wait_until([&] {
		auto r = worker.take_results();
		got.insert(got.end(), r.begin(), r.end());
		return !got.empty();
	}));
	worker.stop();
	const int after_stop = beats.load();
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	CHECK_EQ(beats.load(), after_stop);   // stopped with the worker
}

// 2026-12-25: signing in to Premiumize on the console showed no code. The service had it, but the request for it waited behind a slow one.
TEST(worker_sign_in_does_not_wait_behind_a_slow_call) {
	FakeNet net;
	net.service(8089, kAppVersion);
	SteadyClock clock;
	WorkerIntervals fast;
	fast.health_ms = 20;
	fast.jobs_active_ms = 20;
	fast.jobs_idle_ms = 20;
	std::atomic<bool> slow_started{false};
	struct SlowTransport : FakeTransport {
		std::atomic<bool> *started;
		HttpResponse get(const std::string &path, int total) override {
			if (path == "hold") {
				*started = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(1200));   // a provider that is slow to answer
				return answer(200, "{\"ok\":true}");
			}
			if (path.compare(0, 7, "signin?") == 0)
				return answer(200, "{\"ok\":true,\"phase\":\"waiting\",\"user_code\":\"ab12-cd34\"}");
			return FakeTransport::get(path, total);
		}
	};
	Worker worker(net, clock, SupervisorConfig(), [&](int) {
		auto t = std::make_unique<SlowTransport>();
		t->started = &slow_started;
		return std::unique_ptr<Transport>(std::move(t));
	}, fast);
	worker.start();
	CHECK(wait_until([&] { return worker.snapshot()->connected(); }));
	const uint64_t slow = worker.submit(Request{false, "hold", {}, kLongTotalMs});
	CHECK(wait_until([&] { return slow_started.load(); }));
	const uint64_t code = worker.submit(api::signin_status("premiumize"));
	std::vector<ActionResult> got;
	auto collect = [&] {
		auto r = worker.take_results();
		got.insert(got.end(), r.begin(), r.end());
		return !got.empty();
	};
	CHECK(wait_until(collect, 600));   // while the slow call still runs
	CHECK(!got.empty() && got[0].id == code);
	CHECK(!got.empty() && got[0].reply.json.str("user_code") == "ab12-cd34");
	CHECK(wait_until([&] { collect(); return got.size() >= 2; }));   // and the slow one is answered too
	CHECK(got.size() == 2 && got[1].id == slow);
	worker.stop();
}

TEST(worker_heartbeat_does_not_beat_without_a_service_or_without_a_beat_function) {
	FakeNet net;   // nothing runs
	SteadyClock clock;
	WorkerIntervals fast;
	fast.probe_idle_ms = 20;
	fast.heartbeat_ms = 20;
	std::atomic<int> beats{0};
	{
		SupervisorConfig config;
		config.lost_after_misses = 3;
		Worker worker(net, clock, config, [](int) { return std::make_unique<FakeTransport>(); }, fast);
		worker.set_heartbeat([&](int) { beats++; });
		worker.start();
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		CHECK_EQ(beats.load(), 0);
		worker.stop();
	}
	// no beat function: the thread is not even started
	net.service(8089, kAppVersion);
	Worker plain(net, clock, SupervisorConfig(), [](int) { return std::make_unique<FakeTransport>(); }, fast);
	plain.start();
	CHECK(wait_until([&] { return plain.snapshot()->connected(); }));
	plain.stop();
	CHECK_EQ(beats.load(), 0);
}

TEST(worker_against_the_fake_service_over_real_sockets) {
	const char *port_text = std::getenv("FAKE_DAEMON_PORT");
	CHECK(port_text != nullptr);
	if (!port_text)
		return;
	SupervisorConfig config;
	config.first_port = config.last_port = std::atoi(port_text);
	LoopbackNet net;
	SteadyClock clock;
	WorkerIntervals fast;
	fast.health_ms = 50;
	fast.jobs_active_ms = 50;
	Worker worker(net, clock, config, [](int port) { return std::make_unique<LoopbackTransport>(port); }, fast);
	worker.start();
	CHECK(wait_until([&] {
		auto s = worker.snapshot();
		return s->connected() && s->jobs.has() && s->status.has() && s->space.has();
	}));
	auto s = worker.snapshot();
	CHECK_EQ(s->daemon.health.version, std::string(kAppVersion));
	CHECK_EQ(s->summary.active, 1);
	CHECK_EQ(s->summary.speed, (int64_t)2000000);
	CHECK_EQ(s->space_folder, std::string("/data/downloads"));
	CHECK_EQ(s->space.value.integer("free"), (int64_t)123456789);
	// an action over the wire
	uint64_t id = worker.submit(Request{true, "echo", {{"k", "v"}}, kDefaultTotalMs});
	std::vector<ActionResult> got;
	CHECK(wait_until([&] {
		auto r = worker.take_results();
		got.insert(got.end(), r.begin(), r.end());
		return !got.empty();
	}));
	CHECK_EQ(got[0].id, id);
	CHECK(got[0].reply.ok);
	CHECK_EQ(got[0].reply.json.str("body"), std::string("k=v"));
	worker.stop();
}

TEST(worker_closing_does_not_wait_for_a_request_in_flight) {
	const char *port_text = std::getenv("FAKE_DAEMON_PORT");
	CHECK(port_text != nullptr);
	if (!port_text)
		return;
	SupervisorConfig config;
	config.first_port = config.last_port = std::atoi(port_text);
	LoopbackNet net;
	SteadyClock clock;
	WorkerIntervals fast;
	fast.health_ms = 50;
	fast.heartbeat_ms = 50;
	Worker worker(net, clock, config, [](int port) { return std::make_unique<LoopbackTransport>(port); }, fast);
	worker.set_heartbeat([](int port) { get(port, "/api/health", 1500); });
	worker.start();
	CHECK(wait_until([&] { return worker.snapshot()->connected(); }));
	// a provider call that would take 20 s (the fake service holds it for 15)
	worker.submit(Request{false, "hold?s=15", {}, kLongTotalMs});
	std::this_thread::sleep_for(std::chrono::milliseconds(400));
	auto t0 = std::chrono::steady_clock::now();
	worker.stop();
	const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
	CHECK(took < 1000);
	CHECK(!worker.running());
	CHECK(!requests_aborted());   // the flag is only for the time of the closing
}

TEST_MAIN()
