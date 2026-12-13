#include "check.hpp"
#include "daemon.hpp"
#include "http.hpp"
#include "fakes.hpp"
#include "listener.hpp"
#include "logcapture.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <unistd.h>

using namespace dm;

static SupervisorConfig config() {
	SupervisorConfig c;
	c.elf_path = "/app0/assets/debrid-manager.elf";
	c.bundled_version = "2.0.0";
	return c;
}

static std::string name_of(const Supervisor &s) { return state_name(s.state()); }

// ---------- versions ----------

TEST(versions_compare_number_by_number) {
	CHECK_EQ(compare_versions("2.10", "2.9"), 1);
	CHECK_EQ(compare_versions("2.9", "2.10"), -1);
	CHECK_EQ(compare_versions("2.0.0", "2.0.0"), 0);
	CHECK_EQ(compare_versions("2.0", "2.0.0"), 0);
	CHECK_EQ(compare_versions("2", "2.0.0.0"), 0);
	CHECK_EQ(compare_versions("2.0.1", "2.0"), 1);
	CHECK_EQ(compare_versions("1.9.9", "2.0.0"), -1);
	CHECK_EQ(compare_versions("10.0.0", "9.99.99"), 1);
	CHECK_EQ(compare_versions("2.01", "2.1"), 0);
	CHECK_EQ(compare_versions("2.0.0", "2.0.0.1"), -1);
	CHECK_EQ(compare_versions("123456789012345678901234567890", "99999999999999999999999999999"), 1);
}

TEST(versions_invalid_text_is_older_than_anything_valid) {
	for (const char *bad : {"", "abc", "2.0.x", "2..0", ".2", "2.", "v2.0.0", "2.0.0-beta", " 2.0", "-1"}) {
		CHECK(!valid_version(bad));
		CHECK_EQ(compare_versions(bad, "0"), -1);
		CHECK_EQ(compare_versions(bad, "0.0.0"), -1);
		CHECK_EQ(compare_versions("0", bad), 1);
		CHECK_EQ(compare_versions(bad, "x"), 0); // two invalid ones are equal
	}
	CHECK(valid_version("2.0.0") && valid_version("0") && valid_version("10.20"));
}

TEST(version_matches_the_service) {
	std::ifstream in(DM_APP_H);
	CHECK(in.good());
	std::stringstream all;
	all << in.rdbuf();
	std::string text = all.str();
	auto define = [&](const std::string &name) {
		size_t at = text.find("#define " + name + " ");
		if (at == std::string::npos)
			return std::string();
		size_t eol = text.find('\n', at);
		std::string line = text.substr(at + 9 + name.size(), eol - at - 9 - name.size());
		size_t q1 = line.find('"');
		if (q1 != std::string::npos) {
			size_t q2 = line.find('"', q1 + 1);
			return line.substr(q1 + 1, q2 - q1 - 1);
		}
		return line.substr(0, line.find(' '));
	};
	CHECK_EQ(define("APP_VERSION"), std::string(kAppVersion));
	CHECK_EQ(define("DM_PROTOCOL"), std::to_string(kProtocol));
	CHECK_EQ(define("APP_NAME"), std::string(kAppName));
}

// ---------- the state machine ----------

TEST(supervisor_service_already_running) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.0.0");
	Supervisor s(net, clock, config());
	CHECK_EQ(name_of(s), std::string("probing"));
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK_EQ(s.status().port, 8089);
	CHECK_EQ(s.status().health.version, std::string("2.0.0"));
	CHECK(net.sent.empty());
	CHECK(s.status().warning.empty());
	CHECK(!s.status().started && !s.status().replaced);
}

TEST(supervisor_service_on_a_later_port) {
	FakeNet net;
	FakeClock clock;
	net.foreign(8089);
	net.foreign(8090);
	net.service(8091, "2.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK_EQ(s.status().port, 8091);
	CHECK(net.sent.empty());
}

TEST(supervisor_lowest_port_wins) {
	FakeNet net;
	FakeClock clock;
	net.service(8093, "2.0.0");
	net.service(8091, "2.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(s.status().port, 8091);
}

TEST(supervisor_absent_start_then_connected) {
	FakeNet net;
	FakeClock clock;
	Supervisor s(net, clock, config());
	s.tick();                                   // nothing answers on 8089..8098
	CHECK_EQ(name_of(s), std::string("starting"));
	CHECK(net.sent.empty());                    // the send is the next step, so the screen can say "starting"
	CHECK(s.transitional());
	s.tick();                                   // the ELF goes to the loader
	CHECK_EQ(name_of(s), std::string("waiting"));
	CHECK_EQ(net.sent.size(), (size_t)1);
	CHECK_EQ(net.sent[0], std::string("/app0/assets/debrid-manager.elf"));
	CHECK(s.status().started);
	clock.t += 2000;
	s.tick();                                   // a socket send alone is not proof
	CHECK_EQ(name_of(s), std::string("waiting"));
	net.service(8090, "2.0.0");                 // the first port was busy: it took the next
	clock.t += 250;
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK_EQ(s.status().port, 8090);
	CHECK_EQ(s.sends(), 1);
	CHECK(s.status().reason.empty());
}

TEST(supervisor_absent_loader_missing) {
	FakeNet net;
	FakeClock clock;
	net.send_result = {SendStatus::NoLoader, "refused"};
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK_EQ(s.status().reason,
	         std::string("Debrid Manager needs a background service, and can't find a payload loader to start it."));
	CHECK(s.status().no_loader);   // the startup screen offers Getting started, and the supervisor keeps looking
	CHECK_EQ(s.sends(), 0);
	CHECK(!s.elf_sent());
}

TEST(supervisor_absent_service_file_missing_or_damaged) {
	for (auto status : {SendStatus::Missing, SendStatus::NotElf, SendStatus::TooLarge, SendStatus::Failed}) {
		FakeNet net;
		FakeClock clock;
		net.send_result = {status, ""};
		Supervisor s(net, clock, config());
		s.tick();
		s.tick();
		CHECK_EQ(name_of(s), std::string("failed"));
		if (status == SendStatus::Missing)
			CHECK_EQ(s.status().reason, std::string("The Debrid Manager service is missing from this app"));
		else if (status == SendStatus::Failed)
			CHECK(s.status().reason.find("payload loader did not accept") != std::string::npos);
		else
			CHECK(s.status().reason.find("damaged") != std::string::npos);
	}
}

TEST(supervisor_start_timeout_after_15_seconds) {
	FakeNet net;
	FakeClock clock;
	Supervisor s(net, clock, config());
	s.tick();
	s.tick(); // sent at t = 1000
	for (int i = 0; i < 50; i++) { // 14.5 s of nothing
		clock.t += 290;
		s.tick();
	}
	CHECK_EQ(name_of(s), std::string("waiting"));
	clock.t = 1000 + 14999;
	s.tick();
	CHECK_EQ(name_of(s), std::string("waiting"));
	clock.t = 1000 + 15000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK_EQ(s.status().reason, std::string("The service did not start within 15 seconds"));
	CHECK_EQ(net.sent.size(), (size_t)1); // never sent twice
	// a retry looks again but does not send again
	s.retry();
	CHECK_EQ(name_of(s), std::string("probing"));
	s.tick();
	CHECK_EQ(name_of(s), std::string("waiting"));
	s.tick();
	CHECK_EQ(net.sent.size(), (size_t)1);
	net.service(8089, "2.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
}

TEST(supervisor_answer_just_before_the_deadline_counts) {
	FakeNet net;
	FakeClock clock;
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	clock.t += 15000; // exactly at the deadline, and the service is there
	net.service(8089, "2.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
}

TEST(supervisor_older_service_is_replaced_once) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "1.9.0");
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("replacing"));
	CHECK_EQ(s.status().health.version, std::string("1.9.0"));
	CHECK(net.sent.empty());
	s.tick(); // the bundled ELF goes out; the loader starts it and its lock stops the old copy
	CHECK_EQ(name_of(s), std::string("waiting"));
	CHECK_EQ(net.sent.size(), (size_t)1);
	CHECK(s.status().replaced);
	clock.t += 500;
	s.tick(); // the old one still answers: not good enough
	CHECK_EQ(name_of(s), std::string("waiting"));
	net.service(8089, "2.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK_EQ(s.status().health.version, std::string("2.0.0"));
	CHECK_EQ(s.sends(), 1);
	CHECK(s.status().warning.empty());
	// it vanishes and comes back old: no second replacement
	net.service(8089, "1.9.0");
	for (int i = 0; i < 6; i++) { // answers 1.9.0 while connected: the connection just stays
		clock.t += 2000;
		s.tick();
	}
	CHECK_EQ(net.sent.size(), (size_t)1);
}

TEST(supervisor_replace_never_twice_even_after_a_restart_cycle) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "1.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	net.gone(8089);
	net.service(8089, "2.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	// the service goes away, and an old copy appears
	net.gone(8089);
	for (int i = 0; i < 3; i++) { clock.t += 2000; s.tick(); }
	CHECK_EQ(name_of(s), std::string("probing"));
	net.service(8089, "1.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected")); // used as is, with a note
	CHECK(!s.status().warning.empty());
	CHECK_EQ(net.sent.size(), (size_t)1);
}

TEST(supervisor_older_service_that_never_gives_way) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "1.9.0");
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	clock.t += 15000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected")); // the old one still works
	CHECK_EQ(s.status().health.version, std::string("1.9.0"));
	CHECK(s.status().warning.find("could not be updated") != std::string::npos);
	CHECK_EQ(net.sent.size(), (size_t)1);
}

TEST(supervisor_replace_send_fails_keeps_the_old_service) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "1.9.0");
	net.send_result = {SendStatus::NoLoader, ""};
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	// the running service is older than this app, and nothing can send it the newer one: said plainly, in the words that were approved
	CHECK_EQ(s.status().warning,
	         std::string("The running service is older than this app. Start a payload loader, or update Debrid Manager in Payload "
	                     "Manager, then reopen Debrid Manager."));
	CHECK(!s.status().no_loader);   // it is not a failure of the startup screen: the older service is in use
	CHECK(!s.elf_sent());
	// and it does not try again by itself
	for (int i = 0; i < 4; i++) { clock.t += 2000; s.tick(); }
	CHECK_EQ(net.sent.size(), (size_t)1);
}

TEST(supervisor_missing_or_odd_version_counts_as_older) {
	for (const char *v : {"", "garbage", "1.99"}) {
		FakeNet net;
		FakeClock clock;
		net.service(8089, v);
		Supervisor s(net, clock, config());
		s.tick();
		CHECK_EQ(name_of(s), std::string("replacing"));
	}
}

TEST(supervisor_newer_service_is_left_alone) {
	for (const char *v : {"2.0.1", "2.1", "3.0.0", "2.10.0"}) {
		FakeNet net;
		FakeClock clock;
		net.service(8089, v);
		Supervisor s(net, clock, config());
		s.tick();
		CHECK_EQ(name_of(s), std::string("connected"));
		CHECK(net.sent.empty());
		CHECK(s.status().warning.empty());
	}
}

TEST(supervisor_foreign_program_on_every_port) {
	FakeNet net;
	FakeClock clock;
	for (int p = 8089; p <= 8098; p++)
		net.foreign(p);
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK_EQ(s.status().reason, std::string("Another program uses port 8089"));
	CHECK(net.sent.empty());
}

TEST(supervisor_foreign_program_on_some_ports_is_not_a_failure) {
	FakeNet net;
	FakeClock clock;
	net.foreign(8089); // the service takes the next free port
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("starting"));
	s.tick();
	CHECK_EQ(name_of(s), std::string("waiting"));
	net.service(8090, "2.0.0");
	s.tick();
	CHECK_EQ(s.status().port, 8090);
	CHECK_EQ(name_of(s), std::string("connected"));
}

TEST(supervisor_single_port_range_with_a_foreign_program) {
	FakeNet net;
	FakeClock clock;
	net.foreign(5000);
	SupervisorConfig c = config();
	c.first_port = c.last_port = 5000;
	Supervisor s(net, clock, c);
	s.tick();
	CHECK_EQ(s.status().reason, std::string("Another program uses port 5000"));
}

TEST(supervisor_connected_tracks_health_and_survives_one_miss) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	net.gone(8089);
	clock.t += 2000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected")); // one missed answer is not a loss
	net.service(8089, "2.0.0");
	net.ports[8089].health.uptime_s = 77;
	s.tick();
	CHECK_EQ(s.status().health.uptime_s, (int64_t)77);
	net.gone(8089);
	s.tick();
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected")); // the miss count started over
	s.tick();
	CHECK_EQ(name_of(s), std::string("probing"));
	CHECK_EQ(s.status().port, 0);
}

TEST(supervisor_lost_service_that_the_title_never_started_is_started) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	net.gone(8089);
	for (int i = 0; i < 3; i++) s.tick();
	s.tick(); // probing: nothing; starts it
	CHECK_EQ(name_of(s), std::string("starting"));
	s.tick();
	CHECK_EQ(net.sent.size(), (size_t)1);
}

TEST(supervisor_lost_service_that_the_title_started_is_waited_for) {
	FakeNet net;
	FakeClock clock;
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	net.service(8089, "2.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	net.gone(8089);
	for (int i = 0; i < 3; i++) s.tick();
	s.tick(); // probing: nothing found, and the ELF was sent this launch already
	CHECK_EQ(name_of(s), std::string("waiting"));
	CHECK_EQ(net.sent.size(), (size_t)1);
	clock.t += 15000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK_EQ(s.status().reason, std::string("The Debrid Manager service stopped answering"));
}

TEST(supervisor_retry_after_foreign_failure) {
	FakeNet net;
	FakeClock clock;
	for (int p = 8089; p <= 8098; p++)
		net.foreign(p);
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed")); // a failure is final until retry
	net.gone(8089);
	s.retry();
	s.tick();
	CHECK_EQ(name_of(s), std::string("starting"));
}

TEST(supervisor_never_sends_twice_in_a_launch) {
	FakeNet net;
	FakeClock clock;
	// Starts, connects, is replaced by an old one, is lost, and is lost again
	Supervisor s(net, clock, config());
	s.tick(); s.tick();
	net.service(8089, "2.0.0");
	s.tick();
	for (int round = 0; round < 3; round++) {
		net.gone(8089);
		for (int i = 0; i < 4; i++) { clock.t += 2000; s.tick(); }
		net.service(8089, "2.0.0");
		clock.t += 250;
		s.tick();
	}
	CHECK_EQ(net.sent.size(), (size_t)1);
}

// ---------- the final review: a newer service is never replaced by the bundled one ----------

TEST(supervisor_a_newer_service_that_goes_quiet_is_not_replaced_by_the_bundled_one) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.1.0");
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	net.gone(8089); // an update of the service restarts it: it is briefly absent
	for (int i = 0; i < 3; i++) { clock.t += 2000; s.tick(); }
	CHECK_EQ(name_of(s), std::string("probing"));
	s.tick();
	CHECK_EQ(name_of(s), std::string("waiting")); // waits for it; the bundled 2.0.0 is not sent
	CHECK(net.sent.empty());
	clock.t += 5000;
	net.service(8089, "2.1.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK(net.sent.empty());
}

TEST(supervisor_a_newer_service_that_never_comes_back_fails_without_sending) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.1.0");
	Supervisor s(net, clock, config());
	s.tick();
	net.gone(8089);
	for (int i = 0; i < 3; i++) { clock.t += 2000; s.tick(); }
	s.tick();
	clock.t += 15000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK_EQ(s.status().reason, std::string("The Debrid Manager service stopped answering"));
	s.retry();
	s.tick();
	s.tick();
	CHECK(net.sent.empty()); // still nothing sent: the newer one was seen this launch
}

TEST(supervisor_a_service_update_in_progress_holds_the_start_for_30_seconds) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.0.0"); // the same version as the bundled one: it is being replaced by 2.1.0
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	s.hold_start();
	net.gone(8089);
	for (int i = 0; i < 3; i++) { clock.t += 2000; s.tick(); }
	s.tick();
	CHECK_EQ(name_of(s), std::string("waiting"));
	clock.t += 20000; // longer than the usual 15 s: the hold gives it until 30 s
	s.tick();
	CHECK_EQ(name_of(s), std::string("waiting"));
	CHECK(net.sent.empty());
	net.service(8089, "2.1.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK(net.sent.empty());
}

TEST(supervisor_the_hold_ends_after_30_seconds_and_then_the_bundled_service_starts) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	s.hold_start();
	net.gone(8089);
	for (int i = 0; i < 3; i++) { clock.t += 2000; s.tick(); }
	s.tick();
	clock.t += 30000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK(net.sent.empty());
	s.retry();
	s.tick();
	CHECK_EQ(name_of(s), std::string("starting")); // nothing came: the service the title carries starts
	s.tick();
	CHECK_EQ(net.sent.size(), (size_t)1);
}

// ---------- the final review: the protocol ----------

// ---------- loader help: with no payload loader the supervisor keeps looking, by itself, every 2 s ----------

// A supervisor that has just failed for want of a loader (the clock at 1000)
struct NoLoaderRig {
	FakeNet net;
	FakeClock clock;
	Supervisor s;
	NoLoaderRig() : s(net, clock, config()) {
		net.send_result = {SendStatus::NoLoader, "Could not connect to the service on port 9021 (error 61, Connection refused)"};
		s.tick();
		s.tick();
	}
	// Ticks every 250 ms (the worker's pace) for `ms`
	void run(int ms) {
		for (int t = 0; t < ms; t += 250) {
			clock.t += 250;
			s.tick();
		}
	}
};

TEST(supervisor_no_loader_is_a_failure_with_its_own_flag_and_the_approved_words) {
	NoLoaderRig rig;
	CHECK_EQ(name_of(rig.s), std::string("failed"));
	CHECK(rig.s.status().no_loader);
	CHECK_EQ(rig.s.status().reason, std::string(kNoLoaderText));
	CHECK_EQ(rig.net.sent.size(), (size_t)1);
	// the other failures are not this one, and keep their texts
	for (auto status : {SendStatus::Missing, SendStatus::NotElf, SendStatus::TooLarge, SendStatus::Failed}) {
		FakeNet net;
		FakeClock clock;
		net.send_result = {status, "x"};
		Supervisor s(net, clock, config());
		s.tick();
		s.tick();
		CHECK_EQ(name_of(s), std::string("failed"));
		CHECK(!s.status().no_loader);
		CHECK(s.status().reason.find("payload loader can't") == std::string::npos);
		if (status == SendStatus::Failed)
			CHECK_EQ(s.status().reason, std::string("The payload loader did not accept the Debrid Manager service. Start it again, then choose Try again."));
		else if (status == SendStatus::Missing)
			CHECK_EQ(s.status().reason, std::string("The Debrid Manager service is missing from this app"));
		else
			CHECK_EQ(s.status().reason, std::string("The Debrid Manager service in this app is damaged"));
		for (int i = 0; i < 20; i++) { clock.t += 250; s.tick(); }
		CHECK_EQ(net.sent.size(), (size_t)1);   // only the no-loader failure is watched
	}
}

TEST(supervisor_no_loader_looks_again_about_every_two_seconds) {
	NoLoaderRig rig;
	const int probes_at_failure = rig.net.probes;
	rig.run(1750);                                   // 250 ms ticks: not yet 2 s since the failure
	CHECK_EQ(rig.net.sent.size(), (size_t)1);
	CHECK_EQ(rig.net.probes, probes_at_failure);     // nothing is asked between the rounds
	rig.run(250);                                    // 2 s
	CHECK_EQ(rig.net.sent.size(), (size_t)2);
	CHECK(rig.net.probes > probes_at_failure);       // the ports were looked at too (a service that came by itself)
	CHECK_EQ(name_of(rig.s), std::string("failed"));
	CHECK(rig.s.status().no_loader);
	rig.run(8000);
	CHECK_EQ(rig.net.sent.size(), (size_t)6);        // 2, 4, 6, 8 and 10 s
	CHECK_EQ(rig.s.sends(), 0);
	CHECK(!rig.s.elf_sent());
}

TEST(supervisor_no_loader_goes_on_when_a_loader_appears_and_sends_the_service_as_try_again_does) {
	NoLoaderRig rig;
	rig.run(3000);
	CHECK_EQ(name_of(rig.s), std::string("failed"));
	rig.net.send_result = {SendStatus::Sent, ""};    // elfldr is up now
	rig.run(2000);
	CHECK_EQ(name_of(rig.s), std::string("waiting"));
	CHECK_EQ(rig.s.sends(), 1);
	CHECK(rig.s.elf_sent());
	CHECK(rig.s.status().started);
	CHECK(!rig.s.status().no_loader);
	CHECK(rig.s.status().reason.empty());
	rig.net.service(8089, "2.0.0");                  // the service it started answers
	rig.run(250);
	CHECK_EQ(name_of(rig.s), std::string("connected"));
	CHECK_EQ(rig.s.status().port, 8089);
	CHECK_EQ(rig.s.sends(), 1);                      // sent once, not again
}

TEST(supervisor_no_loader_goes_on_when_the_service_appears_by_itself_and_sends_nothing) {
	NoLoaderRig rig;
	rig.run(1000);
	rig.net.service(8090, "2.0.0");                  // Payload Manager started it
	rig.run(1000);
	CHECK_EQ(name_of(rig.s), std::string("connected"));
	CHECK_EQ(rig.s.status().port, 8090);
	CHECK(rig.s.status().reason.empty());
	CHECK(!rig.s.status().no_loader);
	CHECK_EQ(rig.s.sends(), 0);
	CHECK_EQ(rig.net.sent.size(), (size_t)1);        // only the first, failed, attempt
}

TEST(supervisor_no_loader_an_older_service_that_appears_is_replaced_when_a_loader_is_there_and_kept_when_not) {
	{
		NoLoaderRig rig;
		rig.net.service(8089, "1.9.0");
		rig.run(2000);
		CHECK_EQ(name_of(rig.s), std::string("replacing"));   // found at the 2 s look: the next tick (at once, in the worker) sends
		rig.s.tick();
		// no loader still: the older service is used, with the plain warning (the flow of an older service that cannot be replaced)
		CHECK_EQ(name_of(rig.s), std::string("connected"));
		CHECK(rig.s.status().warning.find("older than this app") != std::string::npos);
		CHECK(!rig.s.status().no_loader);
	}
	{
		NoLoaderRig rig;
		rig.net.service(8089, "1.9.0");
		rig.net.send_result = {SendStatus::Sent, ""};
		rig.run(2000);
		rig.s.tick();
		CHECK_EQ(name_of(rig.s), std::string("waiting"));
		CHECK(rig.s.status().replaced);
		CHECK_EQ(rig.s.sends(), 1);
	}
}

TEST(supervisor_no_loader_try_again_sends_at_once_and_the_watch_starts_over) {
	NoLoaderRig rig;
	rig.run(1000);
	rig.net.send_result = {SendStatus::Sent, ""};
	rig.s.retry();
	CHECK(!rig.s.status().no_loader);
	rig.s.tick();                                    // Probing -> Starting
	rig.s.tick();                                    // sends
	CHECK_EQ(name_of(rig.s), std::string("waiting"));
	CHECK_EQ(rig.s.sends(), 1);
	// and if there is still none, it fails again with the same flag, and the next look is a full 2 s away
	NoLoaderRig again;
	again.run(1000);
	again.s.retry();
	again.s.tick();
	again.s.tick();
	CHECK_EQ(name_of(again.s), std::string("failed"));
	CHECK(again.s.status().no_loader);
	const size_t sent = again.net.sent.size();
	again.run(1750);
	CHECK_EQ(again.net.sent.size(), sent);
	again.run(250);
	CHECK_EQ(again.net.sent.size(), sent + 1);
}

TEST(supervisor_no_loader_a_loader_that_refuses_the_file_becomes_the_other_failure) {
	NoLoaderRig rig;
	rig.net.send_result = {SendStatus::Failed, "the loader stopped taking the file (error 32, Broken pipe)"};
	rig.run(2000);
	CHECK_EQ(name_of(rig.s), std::string("failed"));
	CHECK(!rig.s.status().no_loader);                // its own text, and Try again alone
	CHECK(rig.s.status().reason.find("did not accept") != std::string::npos);
	const size_t sent = rig.net.sent.size();
	rig.run(6000);
	CHECK_EQ(rig.net.sent.size(), sent);             // no longer watched
}

TEST(supervisor_no_loader_watching_adds_no_log_lines_beyond_the_first_two) {
	LogCapture log;
	NoLoaderRig rig;
	const size_t said = log.all().size();
	CHECK(said >= 1);
	rig.run(60000);                                  // a minute of looking: 30 rounds
	CHECK_EQ(rig.net.sent.size(), (size_t)31);
	CHECK_EQ(log.all().size(), said);                // the same outcome again is not said again
	int watching = 0;
	for (const std::string &line : log.all())
		if (line.find("looking again every 2 seconds") != std::string::npos)
			watching++;
	CHECK_EQ(watching, 1);
}

TEST(supervisor_a_service_with_another_protocol_is_not_used) {
	for (int protocol : {0, 2, 99}) {
		FakeNet net;
		FakeClock clock;
		net.service(8089, "2.0.0");
		net.ports[8089].health.protocol = protocol;
		Supervisor s(net, clock, config());
		s.tick();
		CHECK_EQ(name_of(s), std::string("failed"));
		CHECK(s.status().reason.find("does not match this app") != std::string::npos);
		CHECK(s.status().reason.find("version " + std::to_string(protocol)) != std::string::npos);
		CHECK(s.status().reason.find("then choose Try again") != std::string::npos);
		CHECK(net.sent.empty());
		CHECK_EQ(s.status().port, 0);
	}
}

TEST(supervisor_an_older_service_is_replaced_whatever_its_protocol) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "1.9.0");
	net.ports[8089].health.protocol = 0;
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("replacing"));
	s.tick();
	net.service(8089, "2.0.0");
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
}

TEST(supervisor_an_older_service_that_cannot_be_replaced_and_does_not_match_fails) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "1.9.0");
	net.ports[8089].health.protocol = 0;
	net.send_result = {SendStatus::NoLoader, ""};
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK(s.status().reason.find("does not match this app") != std::string::npos);
}

TEST(supervisor_a_connected_service_that_changes_protocol_is_dropped) {
	FakeNet net;
	FakeClock clock;
	net.service(8089, "2.0.0");
	Supervisor s(net, clock, config());
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	net.ports[8089].health.protocol = 2;
	clock.t += 2000;
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK(s.status().reason.find("does not match this app") != std::string::npos);
}

TEST(health_reads_the_boot_id) {
	json::ParseResult doc = json::parse("{\"ok\":true,\"app\":\"Debrid Manager\",\"version\":\"2.0.0\",\"protocol\":1,\"boot_id\":\"6a1-3f-2c\"}");
	CHECK(doc.ok);
	CHECK_EQ(parse_health(doc.value).boot_id, std::string("6a1-3f-2c"));
	json::ParseResult old = json::parse("{\"ok\":true,\"app\":\"Debrid Manager\",\"version\":\"2.0.0\"}");
	CHECK_EQ(parse_health(old.value).boot_id, std::string());
}

// ---------- the real network ----------

static int env_port(const char *name) {
	const char *v = std::getenv(name);
	if (!v) {
		std::printf("  %s is not set: run these tests through run.sh\n", name);
		std::exit(2);
	}
	return std::atoi(v);
}

TEST(loopback_net_probes_health) {
	LoopbackNet net;
	ProbeResult dm = net.health(env_port("FAKE_DAEMON_PORT"));
	CHECK(dm.kind == ProbeKind::DebridManager);
	CHECK_EQ(dm.health.version, std::string(kAppVersion));
	CHECK_EQ(dm.health.mode, std::string("payload"));
	CHECK_EQ(dm.health.protocol, 1);
	CHECK_EQ(dm.health.pid, 1234);
	CHECK_EQ(dm.health.boot_id, std::string("boot-1"));
	CHECK_EQ(dm.health.title_seen_ms_ago, (int64_t)100); // the probe itself carries the title header
	ProbeResult old = net.health(env_port("FAKE_OLD_PORT"));
	CHECK(old.kind == ProbeKind::DebridManager);
	CHECK_EQ(old.health.version, std::string("1.9.0"));
	CHECK(net.health(env_port("FAKE_FOREIGN_PORT")).kind == ProbeKind::Foreign);
	CHECK(net.health(unused_port()).kind == ProbeKind::Down);
}

TEST(loopback_net_a_silent_program_on_the_port_is_foreign) {
	LoopbackNet net;
	int64_t t0 = steady_ms();
	CHECK(net.health(env_port("FAKE_SILENT_PORT")).kind == ProbeKind::Foreign);
	CHECK(steady_ms() - t0 < 2500);
}

static std::string temp_path(const char *tag) {
	const char *dir = std::getenv("TMPDIR");
	return std::string(dir && *dir ? dir : "/tmp") + "/dm-test-" + tag + "-" + std::to_string(getpid());
}

static std::string write_file(const char *tag, const std::string &content) {
	std::string path = temp_path(tag);
	std::ofstream(path, std::ios::binary) << content;
	return path;
}

TEST(check_elf_rejects_missing_non_elf_and_oversized) {
	CHECK(check_elf("/no/such/file.elf").status == SendStatus::Missing);
	CHECK(check_elf("").status == SendStatus::Missing);
	CHECK(check_elf("/tmp").status == SendStatus::Missing); // a directory is no file

	std::string text = write_file("text", "#!/bin/sh\necho hi\n");
	CHECK(check_elf(text).status == SendStatus::NotElf);
	std::string empty = write_file("empty", "");
	CHECK(check_elf(empty).status == SendStatus::NotElf);
	std::string tiny = write_file("tiny", "\x7f" "EL");
	CHECK(check_elf(tiny).status == SendStatus::NotElf);

	std::string good = write_file("good", std::string("\x7f" "ELF") + std::string(100, 'x'));
	int64_t size = 0;
	CHECK(check_elf(good, &size).ok());
	CHECK_EQ(size, (int64_t)104);

	// 64 MiB is the most; a sparse file one byte over is refused without being read
	std::string big = temp_path("big");
	{
		std::ofstream f(big, std::ios::binary);
		f << "\x7f" "ELF";
	}
	CHECK_EQ(truncate(big.c_str(), kMaxElfBytes), 0);
	CHECK(check_elf(big).ok());
	CHECK_EQ(truncate(big.c_str(), kMaxElfBytes + 1), 0);
	CHECK(check_elf(big).status == SendStatus::TooLarge);
	for (const std::string &p : {text, empty, tiny, good, big})
		unlink(p.c_str());
}

TEST(loopback_net_streams_the_elf_to_the_loader) {
	std::string content = std::string("\x7f" "ELF") + std::string(300000, '\0');
	for (size_t i = 0; i < content.size(); i++)
		if (i > 4) content[i] = static_cast<char>((i * 131) >> 3);
	std::string path = write_file("send", content);
	Listener loader;
	LoopbackNet net(loader.port());
	SendResult r = net.send_elf(path);
	CHECK(r.ok());
	CHECK(loader.wait_done());
	CHECK(loader.received() == content); // every byte, then the connection closed
	unlink(path.c_str());
}

TEST(loopback_net_send_errors) {
	Listener loader;
	LoopbackNet net(loader.port());
	CHECK(net.send_elf("/no/such.elf").status == SendStatus::Missing);
	std::string text = write_file("sendtext", "not an elf");
	CHECK(net.send_elf(text).status == SendStatus::NotElf);
	unlink(text.c_str());
	CHECK(loader.received().empty()); // nothing was sent for a rejected file

	std::string good = write_file("sendgood", std::string("\x7f" "ELF") + "abc");
	LoopbackNet nobody(unused_port());
	SendResult r = nobody.send_elf(good);
	CHECK(r.status == SendStatus::NoLoader);
	CHECK(!r.detail.empty());
	// the detail says which call failed with which errno: that is what the klog line of a console without a reachable loader needs
	CHECK(r.detail.find("error " + std::to_string(ECONNREFUSED)) != std::string::npos);
	CHECK(r.detail.find(std::strerror(ECONNREFUSED)) != std::string::npos);
	unlink(good.c_str());
}

TEST(loopback_net_a_loader_that_hangs_up_gives_the_errno) {
	std::string big = write_file("sendhangup", std::string("\x7f" "ELF") + std::string(8u << 20, 'x'));
	Listener loader(Listener::DropAtOnce);
	LoopbackNet net(loader.port());
	SendResult r = net.send_elf(big);
	CHECK(r.status == SendStatus::Failed);
	CHECK(r.detail.find("error ") != std::string::npos);
	unlink(big.c_str());
}

// ---------- the log: what the supervisor found or did, once per launch ----------

static bool any_line_has(const std::vector<std::string> &lines, const std::string &part) {
	for (const std::string &l : lines)
		if (l.find(part) != std::string::npos)
			return true;
	return false;
}

TEST(supervisor_logs_a_missing_loader_with_its_errno_once) {
	LogCapture log;
	FakeNet net;
	FakeClock clock;
	net.send_result = {SendStatus::NoLoader, "Could not connect to the service on port 9021 (error 61, Connection refused)"};
	Supervisor s(net, clock, config());
	s.tick();
	s.tick();
	CHECK_EQ(name_of(s), std::string("failed"));
	CHECK(any_line_has(log.all(), "[Debrid Manager] service: the payload loader is not reachable"));
	CHECK(any_line_has(log.all(), "error 61, Connection refused"));
	const size_t said = log.all().size();
	s.retry();
	s.tick();
	s.tick();
	CHECK_EQ(log.all().size(), said); // the same outcome again is not said again
}

TEST(supervisor_logs_what_it_found_and_what_it_sent) {
	{
		LogCapture log;
		FakeNet net;
		FakeClock clock;
		net.service(8091, "2.0.0");
		Supervisor s(net, clock, config());
		s.tick();
		CHECK(any_line_has(log.all(), "service: found it on port 8091 (version 2.0.0)"));
		s.tick();
		s.tick();
		CHECK_EQ(log.all().size(), (size_t)1);
	}
	{
		LogCapture log;
		FakeNet net;
		FakeClock clock;
		Supervisor s(net, clock, config());
		s.tick();
		s.tick();
		CHECK(any_line_has(log.all(), "service: sent the bundled file to the payload loader"));
	}
	{
		LogCapture log;
		FakeNet net;
		FakeClock clock;
		net.send_result = {SendStatus::Failed, "the loader stopped taking the file (error 32, Broken pipe)"};
		Supervisor s(net, clock, config());
		s.tick();
		s.tick();
		CHECK(any_line_has(log.all(), "the payload loader refused the bundled file: the loader stopped taking the file (error 32"));
	}
}

TEST(real_supervisor_against_the_fake_service) {
	SteadyClock clock;
	LoopbackNet net;
	SupervisorConfig c = config();
	c.first_port = c.last_port = env_port("FAKE_DAEMON_PORT");
	Supervisor s(net, clock, c);
	s.tick();
	CHECK_EQ(name_of(s), std::string("connected"));
	CHECK_EQ(s.status().port, c.first_port);

	// the older fake gets replaced: the loader here records the ELF
	std::string elf = write_file("bundle", std::string("\x7f" "ELF") + "payload");
	Listener loader;
	LoopbackNet net2(loader.port());
	c.first_port = c.last_port = env_port("FAKE_OLD_PORT");
	c.elf_path = elf;
	c.start_timeout_ms = 300;
	Supervisor old(net2, clock, c);
	old.tick();
	CHECK_EQ(name_of(old), std::string("replacing"));
	old.tick();
	CHECK_EQ(name_of(old), std::string("waiting"));
	CHECK(loader.wait_done());
	CHECK_EQ(loader.received(), std::string("\x7f" "ELFpayload"));
	unlink(elf.c_str());
}

TEST_MAIN()
