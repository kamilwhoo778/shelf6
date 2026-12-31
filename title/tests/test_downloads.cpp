// The Downloads model: jobs and Stream Installs as items (words, order, filters, counts, actions and the requests
// they send), the filament's rate, the 60 s speed history and its gaps, and the toasts for state changes.
#include "check.hpp"
#include "downloads_monitor.hpp"
#include "installs.hpp"
#include "question.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace dm;

namespace {

std::string fixture(const std::string &name) {
	const char *dir = std::getenv("DM_FIXTURES");
	std::ifstream file(std::string(dir ? dir : ".") + "/" + name, std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

json::Value parse(const std::string &text) {
	json::ParseResult r = json::parse(text);
	if (!r.ok) {
		std::printf("  bad JSON: %s\n", r.error.c_str());
		check::failures()++;
	}
	return r.value;
}

Snapshot snapshot(const std::string &jobs_file, const std::string &streams_file, int64_t at_ms) {
	Snapshot s;
	s.seq = 1;
	s.daemon.state = DaemonState::Connected;
	s.jobs.value = parse(fixture(jobs_file));
	s.jobs.at_ms = at_ms;
	if (!streams_file.empty()) {
		s.streams.value = parse(fixture(streams_file));
		s.streams.at_ms = at_ms;
	}
	return s;
}

// One job, as GET jobs writes it (the fields the model reads)
std::string job_json(int id, const char *state, const char *name, int64_t total, int64_t done, int64_t speed, const char *extra = "") {
	std::ostringstream o;
	o << "{\"id\":" << id << ",\"kind\":\"url\",\"state\":\"" << state << "\",\"name\":" << json::quote(name) << ",\"total\":" << total
	  << ",\"done\":" << done << ",\"speed\":" << speed << ",\"complete\":" << (std::string(state) == "done" ? "true" : "false")
	  << ",\"err\":\"\",\"note\":\"\",\"nospace\":false,\"needpass\":false,\"waiting_parts\":false,\"x_done\":0,\"x_total\":0" << extra << "}";
	return o.str();
}

json::Value jobs_value(const std::vector<std::string> &jobs) {
	std::string text = "{\"parallel\":2,\"connections\":4,\"jobs\":[";
	for (size_t i = 0; i < jobs.size(); i++)
		text += (i ? "," : "") + jobs[i];
	return parse(text + "]}");
}

Snapshot snap_of(const std::vector<std::string> &jobs, int64_t at_ms) {
	Snapshot s;
	s.daemon.state = DaemonState::Connected;
	s.jobs.value = jobs_value(jobs);
	s.jobs.at_ms = at_ms;
	return s;
}

const dl::Item *find(const std::vector<dl::Item> &items, int id) {
	for (const dl::Item &it : items)
		if (!it.install && it.id == id)
			return &it;
	return nullptr;
}

constexpr int64_t kMB = 1024 * 1024, kGB = 1024 * kMB;

} // namespace

// ---------- items: the words of web jobModel ----------

TEST(a_downloading_job_has_its_numbers_and_words) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-active.json", "", 1000));
	CHECK_EQ(items.size(), (size_t)4);
	const dl::Item &it = items[0];
	CHECK_EQ(it.key, std::string("job:11"));
	CHECK_EQ(it.label, std::string("Downloading"));
	CHECK(it.look == dl::Look::Active && it.phase == dl::Phase::Running);
	CHECK(it.running && it.busy && !it.failed);
	CHECK_EQ(it.source, std::string("TorBox"));
	CHECK_EQ(it.total, 15 * kGB);
	CHECK_EQ(it.metrics, format_bytes(it.done) + " / " + format_bytes(it.total));
	CHECK(it.percent > 45.0 && it.percent < 47.0);
	CHECK_EQ(it.eta, (it.total - it.done + it.speed - 1) / it.speed);
	CHECK_EQ(it.pace, format_speed(it.speed) + " \xC2\xB7 " + format_eta(it.eta) + " left");
	CHECK(it.tone == Tone::Busy);
	CHECK_EQ(items[1].source, std::string("Real-Debrid"));
	CHECK_EQ(items[2].source, std::string("Premiumize"));
	CHECK_EQ(items[3].source, std::string("Direct link"));
	CHECK(items[3].look == dl::Look::Waiting && items[3].label == "Queued" && items[3].pace.empty());
}

TEST(alldebrid_downloads_are_named) {
	Snapshot s = snapshot("jobs-active.json", "", 1000);
	std::string text = s.jobs.value.dump();
	const std::string rd = "\"kind\":\"rd\"";
	CHECK(text.find(rd) != std::string::npos);
	text.replace(text.find(rd), rd.size(), "\"kind\":\"ad\"");
	s.jobs.value = parse(text);
	CHECK_EQ(dl::items_of(s)[1].source, std::string("AllDebrid"));
}

TEST(the_labels_and_looks_of_every_state) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "", 1000));
	const auto word = [&](int id) { return find(items, id)->label; };
	CHECK_EQ(word(21), std::string("Queued"));
	CHECK_EQ(word(22), std::string("Failed"));
	CHECK_EQ(word(23), std::string("Needs password"));   // the flag speaks before the state does
	CHECK_EQ(word(24), std::string("Complete"));
	CHECK_EQ(word(25), std::string("Paused"));
	CHECK_EQ(word(27), std::string("Unpacking"));
	CHECK_EQ(word(28), std::string("Moving"));
	CHECK_EQ(word(29), std::string("Needs storage"));
	CHECK_EQ(word(30), std::string("Waiting for archive parts"));
	CHECK_EQ(word(31), std::string("Cancelled"));
	CHECK_EQ(word(32), std::string("Starting"));
	CHECK(find(items, 21)->look == dl::Look::Waiting);
	CHECK(find(items, 22)->look == dl::Look::Failed && find(items, 22)->tone == Tone::Bad);
	CHECK(find(items, 23)->look == dl::Look::Failed && find(items, 23)->needpass);
	CHECK(find(items, 24)->look == dl::Look::Done && find(items, 24)->tone == Tone::Good);
	CHECK(find(items, 25)->look == dl::Look::Paused);
	CHECK(find(items, 27)->look == dl::Look::Active);        // unpacking with a size: a bar that fills
	CHECK(find(items, 28)->look == dl::Look::Indeterminate); // moving with no size: a sweep
	CHECK(find(items, 29)->look == dl::Look::Failed && find(items, 29)->nospace);
	CHECK(find(items, 30)->look == dl::Look::Waiting);
	CHECK(find(items, 31)->look == dl::Look::Paused);
	// unpacking measures x_done of x_total, not the download's
	CHECK_EQ(find(items, 27)->total, 9 * kGB);
	CHECK(find(items, 27)->post && find(items, 27)->percent > 30.0 && find(items, 27)->percent < 34.0);
	CHECK(find(items, 27)->metrics.find("\xC2\xB7 32%") != std::string::npos);
	CHECK_EQ(find(items, 28)->metrics, std::string("Starting..."));
	CHECK_EQ(find(items, 31)->metrics, std::string("Size unavailable"));
	CHECK_EQ(find(items, 22)->note, std::string("The server closed the connection after 3 tries (HTTP 503)"));
}

TEST(stream_installs_show_as_the_web_page_shows_them) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-active.json", "streams-mixed.json", 1000));
	// four jobs, then the three streams that have an install state (the fourth has none and is not listed)
	CHECK_EQ(items.size(), (size_t)7);
	const dl::Item &a = items[4], &b = items[5], &c = items[6];
	CHECK(a.install && a.key == "install:a1b2c3d4" && a.sid == "a1b2c3d4");
	CHECK_EQ(a.label, std::string("Installing"));
	CHECK(a.look == dl::Look::Active && a.running && a.speed > 0);   // speed_ok: the measured speed is used
	CHECK(a.pace.find("MB/s") != std::string::npos && a.pace.find(" left") != std::string::npos);
	CHECK_EQ(a.note, std::string("The PS5 installer sets the pace."));
	CHECK_EQ(a.source, std::string("Stream Install"));
	CHECK_EQ(b.label, std::string("Installed"));   // the service says so only when the console's own records do
	CHECK(b.look == dl::Look::Done && b.tone == Tone::Good && !b.active);
	CHECK_EQ(c.label, std::string("Install failed"));
	CHECK(c.look == dl::Look::Failed && c.failed);
	CHECK_EQ(c.note, std::string("The PS5 installer refused the package"));
	// without speed_ok the speed is 0 (web: speed_ok ? speed : 0)
	Snapshot s = snapshot("jobs-active.json", "", 1000);
	s.streams.value = parse("{\"streams\":[{\"id\":\"x\",\"install\":\"installing\",\"size\":100,\"served\":10,\"speed\":5000,\"speed_ok\":false,\"name\":\"n\"}]}");
	CHECK_EQ(dl::items_of(s)[4].speed, (int64_t)0);
}

// A low number of connections looks like a fault unless it says why: the PS5 has enough waiting for it
TEST(a_running_install_says_how_many_connections_are_at_work_and_what_it_waits_for) {
	const auto running = [](const std::string &more) {
		Snapshot s = snapshot("jobs-active.json", "", 1000);
		s.streams.value = parse("{\"streams\":[{\"id\":\"x\",\"install\":\"installing\",\"size\":44000000000,\"served\":1000000000,\"name\":\"n\"" + more + "}]}");
		return dl::items_of(s)[4];
	};
	const dl::Item ps5 = running(",\"conns\":16,\"conns_busy\":3,\"ahead\":964689920,\"pace\":\"ps5\"");
	CHECK_EQ(ps5.connections, std::string("3 of 16 connections \xC2\xB7 920 MB ready"));
	CHECK_EQ(ps5.waits, std::string("waiting for the PS5"));
	CHECK_EQ(ps5.note, std::string("The PS5 installer sets the pace."));
	const dl::Item line = running(",\"conns\":16,\"conns_busy\":16,\"ahead\":0,\"pace\":\"download\"");
	CHECK_EQ(line.connections, std::string("16 of 16 connections"));
	CHECK_EQ(line.waits, std::string("waiting for the download"));
	CHECK_EQ(line.note, std::string("The download sets the pace."));
	// not measured yet: no claim about what it waits for
	const dl::Item early = running(",\"conns\":1,\"conns_busy\":1,\"ahead\":0,\"pace\":\"\"");
	CHECK_EQ(early.connections, std::string("1 of 1 connection"));
	CHECK(early.waits.empty());
	CHECK_EQ(early.note, std::string("The PS5 installs it while it downloads."));
	CHECK(running("").connections.empty());   // nothing is being fetched
	// the details panel has them too, between how far it is and what sets the pace
	const dl::Explanation about = dl::explain(ps5);
	CHECK_EQ(about.summary, ps5.metrics);
	CHECK_EQ(about.detail, ps5.connections);
	CHECK_EQ(about.hint, ps5.note);
	// one that waits its turn has none of it
	const std::vector<dl::Item> queue = dl::items_of(snapshot("jobs-active.json", "streams-queue.json", 1000));
	for (const dl::Item &it : queue)
		if (it.install && it.raw != "installing")
			CHECK(it.connections.empty() && it.waits.empty());
}

// Every state a direct install can be in: what it says, and where it counts
TEST(each_install_state_has_its_word_and_its_place) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-active.json", "streams-queue.json", 1000));
	struct Want {
		const char *state, *label;
		Tone tone;
		bool active, queued, attention, finished;
	};
	const Want table[] = {
	    {"waiting", "Waiting", Tone::Busy, false, true, false, false},
	    {"starting", "Starting", Tone::Busy, true, false, false, false},
	    {"installing", "Installing", Tone::Busy, true, false, false, false},
	    {"finishing", "Finishing", Tone::Busy, true, false, false, false},
	    {"needs_answer", "Needs your answer", Tone::Bad, false, false, true, false},
	    {"held", "On hold", Tone::Bad, false, false, true, false},
	    {"installed", "Installed", Tone::Good, false, false, false, true},
	    {"unconfirmed", "Not confirmed", Tone::Busy, false, false, true, false},
	    {"failed", "Install failed", Tone::Bad, false, false, true, false},
	    {"stopped", "Stopped", Tone::Bad, false, false, false, false},
	};
	for (const Want &w : table) {
		const dl::Item *it = nullptr;
		for (const dl::Item &i : items)
			if (i.install && i.raw == w.state)
				it = &i;
		CHECK(it != nullptr);
		if (!it)
			continue;
		CHECK_EQ(it->label, std::string(w.label));
		CHECK(it->tone == w.tone);
		CHECK_EQ(it->active, w.active);
		CHECK_EQ(it->busy, w.active);
		CHECK_EQ(install_is_active(w.state), w.active);
		const dl::Counts c = dl::counts_of({*it});
		CHECK_EQ(c.running, w.active ? 1 : 0);
		CHECK_EQ(c.queued, w.queued ? 1 : 0);
		CHECK_EQ(c.attention, w.attention ? 1 : 0);
		CHECK_EQ(c.finished, w.finished ? 1 : 0);
		CHECK_EQ(dl::matches(*it, dl::Filter::Active), w.active);
		CHECK_EQ(dl::matches(*it, dl::Filter::Attention), w.attention);
		CHECK_EQ(it->look == dl::Look::Done, w.finished);   // only what the console confirms looks finished
		const dl::Explanation e = dl::explain(*it);
		CHECK_EQ(e.heading, std::string(w.label));
		CHECK(!(e.summary + e.detail + e.hint).empty());
	}
	// the strip counts the same: three run, one waits
	const JobsSummary sum = summarize_jobs(json::Value(), parse(fixture("streams-queue.json")));
	CHECK_EQ(sum.active, 3);
	CHECK_EQ(sum.queued, 1);
	// what the service says about it is what the card says
	const dl::Item held = dl::install_item(parse("{\"id\":\"h\",\"install\":\"held\",\"name\":\"n\",\"error\":\"The base game was not installed.\"}"));
	CHECK_EQ(held.note, std::string("The base game was not installed."));
	const dl::Item offline = dl::install_item(parse("{\"id\":\"w\",\"install\":\"waiting\",\"name\":\"n\",\"error\":\"Waiting for the network.\"}"));
	CHECK_EQ(offline.note, std::string("Waiting for the network."));
	// a word this version does not know is shown as it came, and is never green or counted as anything
	const dl::Item odd = dl::install_item(parse("{\"id\":\"o\",\"install\":\"levitating\",\"name\":\"n\"}"));
	CHECK_EQ(odd.label, std::string("levitating"));
	CHECK(odd.tone == Tone::Busy && odd.look != dl::Look::Done && !odd.active);
	const dl::Counts c = dl::counts_of({odd});
	CHECK(c.running == 0 && c.queued == 0 && c.attention == 0 && c.finished == 0 && c.total == 1);
}

TEST(an_install_that_needs_an_answer_asks_its_questions) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-active.json", "streams-queue.json", 1000));
	const dl::Item *it = nullptr;
	for (const dl::Item &i : items)
		if (i.raw == "needs_answer")
			it = &i;
	CHECK(it != nullptr);
	if (!it)
		return;
	const std::vector<dl::Action> a = dl::actions_for(*it, false);
	CHECK_EQ(a.size(), (size_t)2);
	CHECK(a[0].kind == dl::ActionKind::Answer && a[0].label == "Answer" && a[0].primary && a[0].confirm && !a[0].danger);
	CHECK_EQ(a[1].label, std::string("Remove from list"));
	CHECK_EQ(a[0].heading, std::string("Install on the PS5?"));
	CHECK_EQ(a[0].yes, std::string("Install"));
	CHECK_EQ(a[0].no, std::string("Don't install"));
	CHECK_EQ(a[0].body, std::string("Version 01.080 is installed. This package is the older version 01.000. About 60.0 GB is needed and 41.2 GB is free on the console. "
	                                "It can still fit if the PS5 installs to another drive."));
	CHECK_EQ(it->note, std::string("Version 01.080 is installed. This package is the older version 01.000."));
	// both buttons are answers
	const Request yes = dl::request_for(*it, dl::ActionKind::Answer, "1"), no = dl::request_for(*it, dl::ActionKind::Answer, "0");
	CHECK_EQ(yes.path, std::string("install/answer"));
	CHECK_EQ(encode_form(yes.form), "id=" + it->sid + "&go=1");
	CHECK_EQ(encode_form(no.form), "id=" + it->sid + "&go=0");
	CHECK(yes.post);
	// the others: Stop while the PS5 has it, Remove from list otherwise
	for (const dl::Item &i : items)
		if (i.install && i.raw != "needs_answer") {
			const std::vector<dl::Action> b = dl::actions_for(i, false);
			CHECK_EQ(b.size(), (size_t)1);
			CHECK_EQ(b[0].label, std::string(i.active ? "Stop" : "Remove from list"));
		}
}

TEST(the_order_is_the_web_pages) {
	const std::vector<dl::Item> items = dl::ordered(dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000)));
	// running first (the installing stream, then downloading, unpacking, moving, starting jobs in list order),
	// then the other jobs, then the other installs, then the paused
	std::vector<std::string> keys;
	for (const dl::Item &it : items)
		keys.push_back(it.key);
	const std::vector<std::string> want = {"install:a1b2c3d4", "job:26", "job:27", "job:28", "job:32", "job:21", "job:22", "job:23", "job:24",
	                                       "job:29", "job:30", "job:31", "install:e5f6a7b8", "install:c9d0e1f2", "job:25"};
	CHECK_EQ(keys.size(), want.size());
	for (size_t i = 0; i < want.size() && i < keys.size(); i++)
		CHECK_EQ(keys[i], want[i]);
}

TEST(filters_and_counts) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const dl::Counts c = dl::counts_of(items);
	CHECK_EQ(c.total, 15);
	CHECK_EQ(c.running, 5);      // downloading 26, unpacking 27, moving 28, starting 32, installing a1b2c3d4
	CHECK_EQ(c.queued, 1);
	CHECK_EQ(c.attention, 4);    // failed jobs 22, 23, 29 and the failed install
	CHECK_EQ(c.finished, 2);     // 24 is done and complete, and the installed package; 30 is done but waiting for parts
	CHECK_EQ(c.speed, (int64_t)(47.6 * kMB) + (int64_t)(41 * kMB));   // the downloading job and the installing stream
	int active = 0, attention = 0;
	for (const dl::Item &it : items) {
		active += dl::matches(it, dl::Filter::Active);
		attention += dl::matches(it, dl::Filter::Attention);
		CHECK(dl::matches(it, dl::Filter::All));
	}
	CHECK_EQ(active, 5);         // the five that are active: the queued one is not
	CHECK_EQ(attention, 4);
}

// ---------- actions (web jobButtons) ----------

namespace {
std::vector<std::string> labels(const std::vector<dl::Action> &actions) {
	std::vector<std::string> out;
	for (const dl::Action &a : actions)
		out.push_back(a.label);
	return out;
}
}

TEST(each_state_offers_the_actions_the_web_page_does) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const auto of = [&](int id, bool picker = false) { return labels(dl::actions_for(*find(items, id), picker)); };
	using V = std::vector<std::string>;
	CHECK(of(26) == (V{"Pause", "Cancel"}));                                     // downloading
	CHECK(of(21) == (V{"Move to top", "Move up", "Move down", "Pause", "Cancel"}));                                     // queued
	CHECK(of(27) == (V{"Cancel"}));                                              // unpacking: no pause
	CHECK(of(25) == (V{"Resume", "Cancel", "Remove from list", "Delete downloaded files"}));   // paused: its partial files can go
	CHECK(of(25, true) == (V{"Choose another folder", "Resume", "Cancel", "Remove from list", "Delete downloaded files"}));
	CHECK(of(22) == (V{"Retry", "Cancel", "Remove from list", "Delete downloaded files"}));   // failed
	CHECK(of(23) == (V{"Enter password", "Cancel", "Remove from list", "Delete downloaded files"}));   // password: no Retry
	CHECK(of(29) == (V{"Retry", "Cancel", "Remove from list", "Delete downloaded files"}));   // needs storage: Move hidden for now
	CHECK(of(29, true) == (V{"Choose another drive", "Retry", "Cancel", "Remove from list", "Delete downloaded files"}));   // the other drive's prompt, not a plain picker
	CHECK(of(24) == (V{"Remove from list", "Delete downloaded files"}));         // done: its files can go too
	CHECK(of(31) == (V{"Resume", "Remove from list"}));                          // cancelled
	// installs: Stop while running, Remove from list otherwise
	for (const dl::Item &it : items) {
		if (!it.install)
			continue;
		const std::vector<dl::Action> a = dl::actions_for(it, false);
		CHECK_EQ(a.size(), (size_t)1);
		CHECK_EQ(a[0].label, std::string(it.busy ? "Stop" : "Remove from list"));
		CHECK_EQ(a[0].confirm, it.busy);
	}
}

TEST(a_finished_download_with_something_to_install_offers_install_first) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	using V = std::vector<std::string>;
	// done (24): Install comes first and is the one cross does; it only shows when the service lists something installable in it
	const std::vector<dl::Action> done = dl::actions_for(*find(items, 24), false, true);
	CHECK(labels(done) == (V{"Install", "Remove from list", "Delete downloaded files"}));
	CHECK_EQ(dl::primary_action(done)->kind == dl::ActionKind::Install, true);
	CHECK(labels(dl::actions_for(*find(items, 24), false, false)) == (V{"Remove from list", "Delete downloaded files"}));
	// nothing else gains it: a download that is still going, a failed one, a Stream Install
	CHECK(labels(dl::actions_for(*find(items, 26), false, true)) == (V{"Pause", "Cancel"}));
	CHECK(labels(dl::actions_for(*find(items, 22), false, true)) == (V{"Retry", "Cancel", "Remove from list", "Delete downloaded files"}));
	for (const dl::Item &it : items)
		if (it.install)
			CHECK(labels(dl::actions_for(it, false, true)).front() != std::string("Install"));
	// it asks nothing of the service
	const Request r = dl::request_for(*find(items, 24), dl::ActionKind::Install);
	CHECK(r.path.empty());
}

TEST(the_card_has_one_main_action) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const auto main_of = [&](int id) {
		const std::vector<dl::Action> a = dl::actions_for(*find(items, id), false);
		const dl::Action *p = dl::primary_action(a);
		return p ? p->label : std::string("-");
	};
	CHECK_EQ(main_of(26), std::string("Pause"));
	CHECK_EQ(main_of(25), std::string("Resume"));
	CHECK_EQ(main_of(22), std::string("Retry"));
	CHECK_EQ(main_of(23), std::string("Enter password"));
	CHECK_EQ(main_of(24), std::string("Remove from list"));
	CHECK_EQ(main_of(27), std::string("-"));     // unpacking: only Cancel, which is never the main action
}

TEST(cancel_and_stop_ask_first_and_remove_does_not) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	for (int id : {26, 27, 25, 22}) {
		for (const dl::Action &a : dl::actions_for(*find(items, id), true)) {
			const bool asks = a.kind == dl::ActionKind::Cancel;
			// deleting files asks too, but its words are made when it is asked (they name the size and whether the game is installed)
			const bool deletes = a.kind == dl::ActionKind::DeleteFiles;
			CHECK_EQ(a.confirm, asks || deletes);
			CHECK_EQ(a.danger, asks || deletes);
			if (asks)
				CHECK(!a.heading.empty() && !a.body.empty() && !a.yes.empty() && !a.no.empty());
		}
	}
	// the web page's two questions: stopping unpacking or moving keeps what was done; a running download deletes the partial file
	CHECK_EQ(dl::actions_for(*find(items, 27), false)[0].heading, std::string("Stop this operation?"));
	CHECK(dl::actions_for(*find(items, 27), false)[0].body.find("kept") != std::string::npos);
	CHECK_EQ(dl::actions_for(*find(items, 26), false)[1].heading, std::string("Cancel this download?"));
	CHECK(dl::actions_for(*find(items, 26), false)[1].body.find("partial") != std::string::npos);
}

TEST(actions_send_the_web_pages_requests) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const dl::Item &job = *find(items, 26);
	const auto expect = [&](const Request &r, bool post, const std::string &path, const std::string &form) {
		CHECK_EQ(r.post, post);
		CHECK_EQ(r.path, path);
		CHECK_EQ(encode_form(r.form), form);
	};
	expect(dl::request_for(job, dl::ActionKind::Pause), true, "jobs/pause", "id=26");
	expect(dl::request_for(job, dl::ActionKind::Resume), true, "jobs/resume", "id=26");
	expect(dl::request_for(job, dl::ActionKind::Cancel), true, "jobs/cancel", "id=26");
	expect(dl::request_for(job, dl::ActionKind::Remove), true, "jobs/remove", "id=26");
	expect(dl::request_for(job, dl::ActionKind::Password, "p@ss word"), true, "jobs/password", "id=26&password=p%40ss+word");
	expect(dl::request_for(job, dl::ActionKind::Move, "/data/other"), true, "jobs/move", "id=26&folder=%2Fdata%2Fother");
	expect(dl::clear_request(), true, "jobs/clear", "id=0");
	const dl::Item &stream = items[items.size() - 3];
	CHECK(stream.install);
	expect(dl::request_for(stream, dl::ActionKind::Stop), true, "stream/remove", "id=a1b2c3d4&force=1");
	expect(dl::request_for(stream, dl::ActionKind::Remove), true, "stream/remove", "id=a1b2c3d4");
}

TEST(delete_downloaded_files_is_offered_only_when_nothing_is_working_on_them) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const auto offered = [&](const dl::Item &it, bool picker = false) {
		for (const dl::Action &a : dl::actions_for(it, picker, true))
			if (a.kind == dl::ActionKind::DeleteFiles)
				return true;
		return false;
	};
	// finished, failed (a password, no space), paused and "done but waiting for parts": the files are at rest
	for (int id : {22, 23, 24, 25, 29, 30})
		CHECK(offered(*find(items, id)));
	// queued, starting, downloading, unpacking, moving: busy (nothing may be deleted under them); cancelled: its partial file went with it
	for (int id : {21, 26, 27, 28, 31, 32})
		CHECK(!offered(*find(items, id)));
	for (const dl::Item &it : items) {
		if (it.install)
			CHECK(!offered(it));   // a Stream Install has no downloaded files of its own
		CHECK_EQ(dl::can_delete_files(it), offered(it));
	}
	// it sits beside "Remove from list", never instead of it, and the card's own button never deletes
	const std::vector<dl::Action> done = dl::actions_for(*find(items, 24), false);
	CHECK_EQ(done.size(), (size_t)2);
	CHECK(done[0].kind == dl::ActionKind::Remove && done[1].kind == dl::ActionKind::DeleteFiles);
	CHECK(!done[1].primary);
	CHECK_EQ(dl::primary_action(done)->kind == dl::ActionKind::Remove, true);
	CHECK_EQ(done[1].label, std::string("Delete downloaded files"));
	CHECK(done[1].confirm && done[1].danger);
	// the question is asked of the service first (what would go: its files, bytes, the downloads that share the folder), then the deletion
	// carries the token of that question; the service answers both at once and deletes in the background
	const Request ask = dl::delete_preview_request(*find(items, 24));
	CHECK(ask.post);
	CHECK_EQ(ask.path, std::string("installs/delete"));
	CHECK_EQ(encode_form(ask.form), std::string("job=24&preview=1"));
	const Request r = dl::request_for(*find(items, 24), dl::ActionKind::DeleteFiles, "9f3a51c0d2b7e481");
	CHECK(r.post);
	CHECK_EQ(r.path, std::string("installs/delete"));
	CHECK_EQ(encode_form(r.form), std::string("job=24&token=9f3a51c0d2b7e481"));
	CHECK_EQ(r.total_ms, kLongTotalMs);
}

TEST(the_question_of_a_download_names_what_the_service_measured_for_its_shared_folder) {
	// a season of 20 downloads unpacked into one folder: asking about one of them names all of it, not the size of the one
	const json::Value answer = parse("{\"ok\":true,\"preview\":true,\"token\":\"9f3a51c0d2b7e481\",\"kind\":\"job\",\"name\":\"Lantern.Keeper.S01E01.zip\","
	                                       "\"bytes\":90194313216,\"files\":20,\"folders\":1,\"unpacked\":true,\"installed\":false,\"paths\":[\"/data/debrid-manager/downloads/Lantern\"],"
	                                       "\"path_count\":1,\"job_count\":20,\"jobs\":[{\"id\":24,\"name\":\"Lantern.Keeper.S01E01.zip\"}],\"item_count\":1}");
	const inst::DeletePreview scope = inst::parse_delete_preview(answer);
	CHECK(scope.valid);
	CHECK_EQ(scope.token, std::string("9f3a51c0d2b7e481"));
	CHECK_EQ(scope.jobs, 20);
	CHECK_EQ(scope.paths.size(), (size_t)1);
	// the Install list does not know the download (it is not listed yet): the service's own count of the items inside is what says
	CHECK_EQ(inst::delete_question("Lantern Keeper", scope, inst::GameState::Unknown),
	         std::string("Delete the downloaded files of Lantern Keeper: 20 files and the unpacked game, 84.0 GB, shared by 20 downloads? "
	                     "It is not installed, so you would need to download it again."));
	// the Install list says it is installed: that wins, whatever the folder holds
	CHECK_EQ(inst::delete_question("Lantern Keeper", scope, inst::GameState::Installed),
	         std::string("Delete the downloaded files of Lantern Keeper: 20 files and the unpacked game, 84.0 GB, shared by 20 downloads? "
	                     "The installed game stays on your console."));
	// a single download that holds one archive: nothing shared, nothing unpacked
	const inst::DeletePreview one = inst::parse_delete_preview(
	    parse("{\"ok\":true,\"token\":\"a1\",\"kind\":\"job\",\"bytes\":2147483648,\"files\":1,\"unpacked\":false,\"job_count\":1,\"item_count\":0}"));
	CHECK_EQ(inst::delete_question("Movie.zip", one),
	         std::string("Delete the downloaded files of Movie.zip: 1 file, 2.0 GB? You would need to download it again."));
	// a refusal is not a question
	CHECK(!inst::parse_delete_preview(parse("{\"ok\":false,\"error\":\"Another download into the same folder is still working.\",\"code\":\"busy\"}")).valid);
}

TEST(a_job_whose_files_are_being_deleted_offers_nothing) {
	std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	dl::Item &done = *const_cast<dl::Item *>(find(items, 24));
	CHECK(dl::can_delete_files(done));
	CHECK(!dl::actions_for(done, false).empty());
	done.deleting = true;
	CHECK(!dl::can_delete_files(done));
	CHECK(dl::actions_for(done, false, true).empty());   // not even Install, Remove or a second delete: wait for the answer
	CHECK(dl::primary_action(dl::actions_for(done, false)) == nullptr);
}

TEST(the_shimmer_is_tied_to_the_rate) {
	CHECK_EQ(dl::shimmer_speed(0), 0.0f);
	CHECK_EQ(dl::shimmer_speed(-5), 0.0f);
	CHECK(dl::shimmer_speed(50 * 1024) >= 36.0f && dl::shimmer_speed(50 * 1024) < 40.0f);   // a trickle still moves
	float last = 0.0f;
	for (int64_t bps : {int64_t(100000), int64_t(1000000), 5 * kMB, 20 * kMB, 50 * kMB, 150 * kMB}) {
		const float v = dl::shimmer_speed(bps);
		CHECK(v > last);
		last = v;
	}
	CHECK(std::fabs(dl::shimmer_speed(150 * 1000 * 1000) - 400.0f) < 1.0f);
	CHECK_EQ(dl::shimmer_speed(100 * kGB), 400.0f);   // capped
	CHECK(dl::rate_class(35 * kMB) > dl::rate_class(2 * kMB));
	CHECK_EQ(dl::rate_class(0), 0.0f);
	CHECK(dl::rate_class(100 * kGB) <= 1.0f);
}

TEST(the_chart_scale_is_a_round_number_above_the_peak) {
	CHECK_EQ(dl::chart_ceiling(0.0), 1.0e6);              // never below 1 MB/s
	CHECK_EQ(dl::chart_ceiling(500.0), 1.0e6);
	CHECK(dl::chart_ceiling(1.2e6) == 1.5e6);
	CHECK(dl::chart_ceiling(36.7e6) == 50e6);
	CHECK(dl::chart_ceiling(50e6) == 50e6);
	CHECK(dl::chart_ceiling(50.1e6) == 75e6);
	CHECK(dl::chart_ceiling(76e6) == 100e6);
	for (double v = 1.0e6; v < 4.0e9; v *= 1.37)
		CHECK(dl::chart_ceiling(v) >= v);
}

// ---------- the speed history ----------

namespace {
std::vector<std::pair<std::string, double>> speeds(double a, double b = -1) {
	std::vector<std::pair<std::string, double>> v = {{"job:1", a}};
	if (b >= 0)
		v.push_back({"job:2", b});
	return v;
}
}

TEST(a_minute_of_one_second_polls_is_about_sixty_samples) {
	SpeedHistory h;
	for (int i = 0; i < 90; i++)
		CHECK(h.record(10000 + i * 1000, speeds(1000.0 + i)));
	const std::vector<SparkPoint> s = h.series("job:1");
	// ages 0 .. 60 s: 61 samples inside the window, the interpolated edge point is the 60 s one
	CHECK(s.size() >= 60 && s.size() <= 62);
	CHECK_EQ(s.back().age_s, 0.0f);
	CHECK_EQ(s.back().bps, 1089.0);
	CHECK_EQ(s.front().age_s, 60.0f);
	for (size_t i = 1; i < s.size(); i++) {
		CHECK(s[i].age_s < s[i - 1].age_s);           // oldest first
		CHECK(!s[i].gap_before);
	}
	CHECK(h.samples("job:1") <= 62);                  // nothing older is kept
	CHECK_EQ(h.newest_ms(), (int64_t)(10000 + 89 * 1000));
}

TEST(a_missed_poll_makes_no_spike_and_a_long_gap_breaks_the_line) {
	SpeedHistory h;
	h.record(1000, speeds(10e6));
	h.record(2000, speeds(10e6));
	h.record(4000, speeds(10e6));        // one poll missed: 2 s apart, joined
	h.record(9000, speeds(10e6));        // five missed: a gap
	h.record(10000, speeds(10e6));
	const std::vector<SparkPoint> s = h.series("job:1");
	CHECK_EQ(s.size(), (size_t)5);
	CHECK(!s[2].gap_before);             // 2 s: no break
	CHECK(s[3].gap_before);              // 5 s: break before it
	CHECK(!s[4].gap_before);
	// nothing was invented: five samples, every one the service's own number, no zero between
	for (const SparkPoint &p : s)
		CHECK_EQ(p.bps, 10e6);
	CHECK_EQ(h.peak("job:1"), 10e6);
}

TEST(old_answers_and_repeats_are_ignored_and_gone_items_are_forgotten) {
	SpeedHistory h;
	CHECK(h.record(5000, speeds(1, 2)));
	CHECK(!h.record(5000, speeds(9, 9)));    // the same answer again
	CHECK(!h.record(4000, speeds(9, 9)));    // an older one
	CHECK_EQ(h.latest("job:1"), 1.0);
	CHECK(h.record(6000, speeds(3)));         // job 2 is gone
	CHECK_EQ(h.samples("job:2"), (size_t)0);
	CHECK(h.series("job:2").empty());
	CHECK_EQ(h.latest("job:1"), 3.0);
	CHECK_EQ(h.samples("job:1"), (size_t)2);
	CHECK(h.series("job:never").empty());
}

TEST(the_line_enters_the_window_from_its_edge) {
	SpeedHistory h;
	h.record(1000, speeds(0.0));
	h.record(1500, speeds(100.0));
	h.record(62000, speeds(100.0));          // 60 s later: only the newest is inside the window (a gap lies between)
	std::vector<SparkPoint> s = h.series("job:1");
	CHECK_EQ(s.size(), (size_t)1);           // the sample before is 60 s older: a gap, so no edge point
	SpeedHistory g;
	for (int i = 0; i <= 61; i++)
		g.record(1000 + i * 1000, speeds(i * 10.0));
	g.record(63300, speeds(620.0));            // the window's edge, 3300, falls between the samples at 3000 and 4000
	s = g.series("job:1");
	CHECK_EQ(s.front().age_s, 60.0f);
	CHECK(std::fabs(s.front().bps - 23.0) < 0.01);   // 30% of the way from 20 to 30: on the line between two real samples
}

TEST(a_stream_has_its_own_history_next_to_the_jobs) {
	DownloadsMonitor m;
	Snapshot s = snapshot("jobs-active.json", "streams-mixed.json", 1000);
	m.observe(s);
	s.jobs.at_ms = s.streams.at_ms = 2000;
	m.observe(s);
	CHECK_EQ(m.history().samples("install:a1b2c3d4"), (size_t)2);
	CHECK_EQ(m.history().samples("job:11"), (size_t)2);
	CHECK(m.history().latest("job:11") > 0.0);
	CHECK_EQ(m.history().latest("job:14"), 0.0);         // queued: no speed
}

// ---------- state changes become toasts ----------

TEST(nothing_is_announced_on_the_first_snapshot) {
	DownloadsMonitor m;
	const Snapshot s = snapshot("jobs-full.json", "streams-mixed.json", 1000);   // done, failed, delivered ones are all in it
	CHECK(m.observe(s).empty());
	CHECK(m.observe(s).empty());          // and the same answer again says nothing either
	Snapshot later = s;
	later.jobs.at_ms = later.streams.at_ms = 2000;
	CHECK(m.observe(later).empty());      // a newer answer with the same states: still nothing
}

TEST(a_job_that_finishes_is_announced_once) {
	DownloadsMonitor m;
	CHECK(m.observe(snap_of({job_json(1, "downloading", "Game.pkg", 1000, 500, 100)}, 1000)).empty());
	CHECK(m.observe(snap_of({job_json(1, "downloading", "Game.pkg", 1000, 900, 100)}, 2000)).empty());
	std::vector<Event> e = m.observe(snap_of({job_json(1, "done", "Game.pkg", 1000, 1000, 0)}, 3000));
	CHECK_EQ(e.size(), (size_t)1);
	CHECK(e[0].outcome == Outcome::Finished && e[0].kind == ToastKind::Success);
	CHECK_EQ(e[0].text, std::string("Game.pkg finished downloading."));
	CHECK_EQ(e[0].key, std::string("job:1"));
	CHECK(m.observe(snap_of({job_json(1, "done", "Game.pkg", 1000, 1000, 0)}, 4000)).empty());   // still done: no repeat
	CHECK(m.observe(snap_of({job_json(1, "done", "Game.pkg", 1000, 1000, 0)}, 4000)).empty());   // the same answer: no repeat
}

TEST(a_restart_of_the_service_forgets_what_was_kept_by_job_number) {
	DownloadsMonitor m;
	m.observe(snap_of({job_json(1, "downloading", "Old.pkg", 1000, 500, 100)}, 1000));
	m.observe(snap_of({job_json(1, "downloading", "Old.pkg", 1000, 900, 100)}, 2000));
	CHECK_EQ(m.history().samples("job:1"), (size_t)2);
	CHECK_EQ(m.service_epoch(), 0u);
	// the service restarts: job 1 is now another download, and it is already done. Not "Old.pkg finished", and not a speed line
	// that continues the old one; and since the first answer of a start only learns what is there, no toast either
	Snapshot after = snap_of({job_json(1, "done", "New.pkg", 10, 10, 0)}, 5000);
	after.service_epoch = 1;
	CHECK(m.observe(after).empty());
	CHECK_EQ(m.service_epoch(), 1u);
	CHECK_EQ(m.history().samples("job:1"), (size_t)1);
	CHECK(m.items().size() == 1 && m.items()[0].name == "New.pkg");
	// afterwards it is watched again as before
	Snapshot next = snap_of({job_json(1, "done", "New.pkg", 10, 10, 0), job_json(2, "downloading", "Two.pkg", 100, 5, 1)}, 6000);
	next.service_epoch = 1;
	CHECK(m.observe(next).empty());
	Snapshot fin = snap_of({job_json(1, "done", "New.pkg", 10, 10, 0), job_json(2, "done", "Two.pkg", 100, 100, 0)}, 7000);
	fin.service_epoch = 1;
	CHECK_EQ(m.observe(fin).size(), (size_t)1);
}

TEST(a_failure_is_announced_with_its_reason_and_again_after_a_retry) {
	DownloadsMonitor m;
	m.observe(snap_of({job_json(1, "downloading", "A.pkg", 1000, 100, 50)}, 1000));
	std::vector<Event> e = m.observe(snap_of({job_json(1, "failed", "A.pkg", 1000, 100, 0, ",\"err\":\"Connection reset\"")}, 2000));
	CHECK_EQ(e.size(), (size_t)1);
	CHECK(e[0].outcome == Outcome::Failed && e[0].kind == ToastKind::Error);
	CHECK_EQ(e[0].text, std::string("A.pkg failed: Connection reset"));
	// the error text changes while it stays failed: not a new transition
	CHECK(m.observe(snap_of({job_json(1, "failed", "A.pkg", 1000, 100, 0, ",\"err\":\"Connection reset again\"")}, 3000)).empty());
	// a retry, then it fails again: announced again
	CHECK(m.observe(snap_of({job_json(1, "downloading", "A.pkg", 1000, 100, 50)}, 4000)).empty());
	CHECK_EQ(m.observe(snap_of({job_json(1, "failed", "A.pkg", 1000, 120, 0)}, 5000)).size(), (size_t)1);
}

TEST(passwords_and_storage_are_announced_as_what_they_need) {
	DownloadsMonitor m;
	m.observe(snap_of({job_json(1, "downloading", "B.rar", 1000, 100, 50), job_json(2, "downloading", "C.pkg", 1000, 100, 50)}, 1000));
	std::vector<Event> e = m.observe(snap_of({job_json(1, "failed", "B.rar", 1000, 1000, 0, ",\"err\":\"needs a password\",\"needpass\":true"),
	                                          job_json(2, "failed", "C.pkg", 1000, 100, 0, ",\"err\":\"no room\",\"nospace\":true")}, 2000));
	CHECK_EQ(e.size(), (size_t)2);
	CHECK(e[0].outcome == Outcome::NeedsPassword && e[0].kind == ToastKind::Warning);
	CHECK_EQ(e[0].text, std::string("B.rar needs a password. Open Downloads to enter it."));
	CHECK(e[1].outcome == Outcome::NeedsStorage);
	CHECK_EQ(e[1].text, std::string("C.pkg needs more free space."));
}

TEST(a_job_that_appears_already_finished_is_announced_but_one_that_is_still_going_is_not) {
	DownloadsMonitor m;
	m.observe(snap_of({job_json(1, "downloading", "A.pkg", 1000, 100, 50)}, 1000));
	std::vector<Event> e = m.observe(snap_of({job_json(1, "downloading", "A.pkg", 1000, 200, 50), job_json(2, "done", "Quick.pkg", 10, 10, 0),
	                                          job_json(3, "queued", "Later.pkg", 10, 0, 0)}, 2000));
	CHECK_EQ(e.size(), (size_t)1);       // added and finished between two polls
	CHECK_EQ(e[0].key, std::string("job:2"));
}

TEST(waiting_for_parts_is_not_finished_and_user_choices_are_not_announced) {
	DownloadsMonitor m;
	m.observe(snap_of({job_json(1, "downloading", "A.rar", 10, 5, 1), job_json(2, "downloading", "B.pkg", 10, 5, 1)}, 1000));
	std::vector<Event> e = m.observe(snap_of({job_json(1, "done", "A.rar", 10, 10, 0, ",\"waiting_parts\":true,\"complete\":false"),
	                                          job_json(2, "paused", "B.pkg", 10, 5, 0)}, 2000));
	CHECK(e.empty());
	CHECK(m.observe(snap_of({job_json(1, "done", "A.rar", 10, 10, 0), job_json(2, "cancelled", "B.pkg", 10, 5, 0)}, 3000)).size() == 1);   // now complete
	// removing an entry says nothing
	CHECK(m.observe(snap_of({}, 4000)).empty());
}

TEST(stream_installs_announce_what_happened_to_them) {
	DownloadsMonitor m;
	const auto streams = [](const char *state, const char *error) {
		return std::string("{\"streams\":[{\"id\":\"ab12\",\"install\":\"") + state + "\",\"size\":100,\"served\":50,\"speed\":0,\"speed_ok\":false,\"name\":\"Paper.pkg\",\"error\":\"" + error + "\"}]}";
	};
	Snapshot s = snap_of({}, 1000);
	s.streams.value = parse(streams("installing", ""));
	s.streams.at_ms = 1000;
	CHECK(m.observe(s).empty());
	s.jobs.at_ms = s.streams.at_ms = 2000;
	s.streams.value = parse(streams("installed", ""));
	std::vector<Event> e = m.observe(s);
	CHECK_EQ(e.size(), (size_t)1);
	CHECK(e[0].outcome == Outcome::Installed && e[0].kind == ToastKind::Success);
	CHECK_EQ(e[0].text, std::string("Paper.pkg is installed."));
	s.jobs.at_ms = s.streams.at_ms = 3000;
	s.streams.value = parse(streams("failed", "refused"));
	e = m.observe(s);
	CHECK_EQ(e.size(), (size_t)1);
	CHECK(e[0].outcome == Outcome::InstallFailed && e[0].kind == ToastKind::Error);
	CHECK_EQ(e[0].text, std::string("Installing Paper.pkg failed: refused"));
	// only "installed" is good news
	int at = 4000;
	const auto now = [&](const char *state) {
		s.jobs.at_ms = s.streams.at_ms = at += 1000;
		s.streams.value = parse(streams(state, ""));
		return m.observe(s);
	};
	for (const char *quiet : {"waiting", "starting", "installing", "finishing", "held", "stopped", "levitating"})
		CHECK(now(quiet).empty());
	e = now("needs_answer");
	CHECK(e.size() == 1 && e[0].kind == ToastKind::Warning);
	CHECK_EQ(e[0].text, std::string("Paper.pkg needs your answer. Open Downloads to give it."));
	e = now("unconfirmed");
	CHECK(e.size() == 1 && e[0].kind == ToastKind::Warning);
	CHECK_EQ(e[0].text, std::string("The PS5 has not confirmed that Paper.pkg is installed."));
}

TEST(a_long_name_is_cut_for_a_toast) {
	CHECK_EQ(short_name("short.pkg"), std::string("short.pkg"));
	const std::string cut = short_name(std::string(100, 'a'));
	CHECK_EQ(cut.size(), (size_t)44);
	CHECK(cut.compare(41, 3, "...") == 0);
	// UTF-8 is cut between characters, never inside one
	const std::string utf = short_name(std::string("\xC3\xA9") + std::string(60, 'e') + "\xC3\xA9", 10);
	CHECK_EQ(utf, std::string("\xC3\xA9") + "eeeeee" + "...");   // seven characters, then "..."
}

TEST(the_monitor_does_its_work_only_for_a_new_answer) {
	DownloadsMonitor m;
	CHECK_EQ(m.revision(), (uint64_t)0);
	CHECK(m.observe(Snapshot()).empty());   // nothing fetched yet
	CHECK_EQ(m.revision(), (uint64_t)0);
	Snapshot s = snap_of({job_json(1, "downloading", "A.pkg", 1000, 100, 50)}, 1000);
	m.observe(s);
	CHECK_EQ(m.revision(), (uint64_t)1);
	CHECK_EQ(m.items().size(), (size_t)1);
	m.observe(s);
	CHECK_EQ(m.revision(), (uint64_t)1);
	s.jobs.at_ms = 2000;
	m.observe(s);
	CHECK_EQ(m.revision(), (uint64_t)2);
}

// ---------- the totals the rail and the strip show ----------

TEST(a_stream_install_counts_in_the_summary_and_has_its_own_ring) {
	Snapshot s = snapshot("jobs-active.json", "streams-mixed.json", 1000);
	const JobsSummary sum = summarize_jobs(s.jobs.value, s.streams.value);
	CHECK_EQ(sum.total, 4);
	CHECK_EQ(sum.active, 3 + 1);      // three downloading and the installing stream
	CHECK_EQ(sum.queued, 1);          // the queued one is counted apart
	CHECK_EQ(sum.speed, (int64_t)(35 * kMB + 12 * kMB + (int64_t)(6.5 * kMB) + 41 * kMB));
	s.summary = sum;
	// Downloads' ring is about the downloads alone
	const Progress p = downloads_progress(s);
	CHECK_EQ(p.active, 3);
	CHECK(p.known && p.fraction > 0.0 && p.fraction < 1.0);
	Snapshot t = snapshot("jobs-active.json", "", 1000);
	CHECK_EQ(downloads_progress(t).active, 3);
	CHECK(std::fabs(downloads_progress(t).fraction - p.fraction) < 1e-9);
	// Install's is about the installs: this one, and what the console's installer is doing with the downloaded packages
	const Progress i = installs_progress(s, InstallActivity{});
	CHECK_EQ(i.active, 1);
	const json::Value &stream = s.streams.value["streams"].items()[0];
	CHECK(i.known && std::fabs(i.fraction - stream.number("served") / stream.number("size")) < 1e-9);
	CHECK_EQ(installs_progress(s, InstallActivity{2, 3}).active, 1 + 2);   // waiting ones are not active
	const Progress none = installs_progress(t, InstallActivity{});
	CHECK(none.active == 0 && !none.known);
	const Progress smp = installs_progress(t, InstallActivity{1, 0});
	CHECK(smp.active == 1 && !smp.known);
}

// A downloaded package that the console installs without ShadowMountPlus goes through the same queue in the service, which lists it
// in GET streams too. It is in GET installs already: it must not show or count twice.
TEST(a_downloaded_package_being_installed_is_not_a_stream_install) {
	Snapshot s = snapshot("jobs-active.json", "", 1000);
	s.streams.value = parse("{\"streams\":["
	                        "{\"id\":\"loc1\",\"kind\":\"file\",\"install\":\"installing\",\"size\":100,\"served\":50,\"speed\":900000000,\"speed_ok\":true,\"name\":\"Here.pkg\"},"
	                        "{\"id\":\"loc2\",\"kind\":\"file\",\"install\":\"waiting\",\"size\":100,\"served\":0,\"name\":\"Next.pkg\"},"
	                        "{\"id\":\"web1\",\"kind\":\"rd\",\"install\":\"waiting\",\"size\":100,\"served\":0,\"name\":\"Web.pkg\"}]}");
	s.streams.at_ms = 1000;
	const JobsSummary with = summarize_jobs(s.jobs.value, s.streams.value), without = summarize_jobs(s.jobs.value, json::Value());
	CHECK_EQ(with.active, without.active);
	CHECK_EQ(with.speed, without.speed);
	CHECK_EQ(with.queued, without.queued + 1);   // the one from the web
	CHECK_EQ(installs_progress(s, InstallActivity{1, 1}).active, 1);
	const std::vector<dl::Item> all = dl::items_of(s), shown = dl::installs_of(all);
	CHECK_EQ(shown.size(), (size_t)1);
	CHECK_EQ(shown[0].sid, std::string("web1"));
	// it is still followed, so that a toast says how it went
	CHECK(std::any_of(all.begin(), all.end(), [](const dl::Item &it) { return it.sid == "loc1" && it.local; }));
}

// The Downloads screen has what is saved as a file, the Install screen what is installed while it downloads
TEST(downloads_and_stream_installs_each_have_their_own_screen) {
	const std::vector<dl::Item> all = dl::items_of(snapshot("jobs-mixed.json", "streams-queue.json", 1000));
	const std::vector<dl::Item> jobs = dl::downloads_of(all), installs = dl::installs_of(all);
	CHECK_EQ(jobs.size() + installs.size(), all.size());
	CHECK(!jobs.empty() && std::none_of(jobs.begin(), jobs.end(), [](const dl::Item &it) { return it.install; }));
	// what runs, then what waits for the player, then what comes next, then what went wrong, and what is installed at the end
	std::vector<std::string> states;
	for (const dl::Item &it : installs)
		states.push_back(it.raw);
	const std::vector<std::string> want = {"installing", "finishing", "starting", "needs_answer", "waiting", "held", "unconfirmed", "failed", "stopped", "installed"};
	CHECK(states == want);
}

TEST(an_install_is_called_by_its_game_when_the_package_names_it) {
	const dl::Item named = dl::install_item(parse("{\"id\":\"a\",\"kind\":\"rd\",\"install\":\"waiting\",\"size\":4000000000,\"name\":\"lk.v104.pkg\",\"title\":\"Lantern Keeper\",\"package_kind\":\"patch\"}"));
	CHECK_EQ(named.title, std::string("Lantern Keeper"));
	CHECK_EQ(named.name, std::string("lk.v104.pkg"));
	CHECK_EQ(named.what, std::string("Patch  \xC2\xB7  3.7 GB"));
	const dl::Item bare = dl::install_item(parse("{\"id\":\"b\",\"kind\":\"rd\",\"install\":\"waiting\",\"name\":\"lk.v104.pkg\"}"));
	CHECK_EQ(bare.title, std::string("lk.v104"));
	CHECK_EQ(bare.what, std::string("Package"));
	CHECK_EQ(dl::install_item(parse("{\"id\":\"c\",\"install\":\"waiting\",\"package_kind\":\"base\",\"name\":\"n\"}")).what, std::string("Base game"));
	CHECK_EQ(dl::install_item(parse("{\"id\":\"d\",\"install\":\"waiting\",\"package_kind\":\"dlc\",\"name\":\"n\"}")).what, std::string("DLC"));
}

// One count of "active" for the strip, the rail badge and the list header
TEST(active_means_transferring_everywhere) {
	const char *jobs[] = {"jobs-active.json", "jobs-mixed.json", "jobs-full.json"};
	for (const char *file : jobs) {
		Snapshot s = snapshot(file, "streams-mixed.json", 1000);
		s.summary = summarize_jobs(s.jobs.value, s.streams.value);
		const dl::Counts c = dl::counts_of(dl::items_of(s));
		CHECK_EQ(c.running, s.summary.active);
		CHECK_EQ(c.queued, s.summary.queued);
		CHECK_EQ(c.speed, s.summary.speed);
		CHECK_EQ(downloads_progress(s).active + installs_progress(s, InstallActivity{}).active, s.summary.active);
		for (const dl::Item &it : dl::items_of(s))
			if (it.raw == "queued" || it.raw == "paused" || it.raw == "failed" || it.raw == "done")
				CHECK(!it.active);
	}
	// the mixed list has a queued, a failed, a password, a done and a paused job: nothing transfers
	Snapshot m = snapshot("jobs-mixed.json", "", 1000);
	m.summary = summarize_jobs(m.jobs.value, m.streams.value);
	CHECK_EQ(m.summary.active, 0);
	CHECK_EQ(m.summary.queued, 1);
	CHECK_EQ(downloads_progress(m).active, 0);
	CHECK_EQ(strip_text(m).transfers, std::string("1 queued"));
	CHECK(!strip_text(m).transfers_active);
	Snapshot a = snapshot("jobs-active.json", "", 1000);
	a.summary = summarize_jobs(a.jobs.value, a.streams.value);
	CHECK_EQ(strip_text(a).transfers, std::string("3 active, 53.5 MB/s"));
	CHECK_EQ(dl::counts_of(dl::items_of(a)).queued, 1);
}

// The side panel's words for what is not transferring
TEST(non_transferring_items_explain_themselves) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const auto about = [&](int id) { return dl::explain(*find(items, id)); };
	const dl::Explanation failed = about(22);
	CHECK_EQ(failed.heading, std::string("Download failed"));
	CHECK(failed.detail.find("server closed the connection") != std::string::npos);   // the error as it came
	CHECK(failed.hint.find("Retry") == 0);
	CHECK(failed.summary.find("Stopped at ") == 0 && failed.summary.find(" of ") != std::string::npos);
	CHECK_EQ(about(23).heading, std::string("Password needed"));
	CHECK(!about(23).detail.empty() && !about(23).hint.empty());
	CHECK_EQ(about(29).heading, std::string("Not enough space"));
	// both ways out, in one sentence: room made on the PS5, or another drive (which is also the card's main action)
	CHECK_EQ(about(29).hint, std::string("Free some space on the PS5, or choose another drive."));
	const dl::Explanation paused = about(25);
	CHECK_EQ(paused.heading, std::string("Paused"));
	CHECK_EQ(paused.summary, std::string("Paused at 21.8 GB of 62.0 GB"));
	CHECK_EQ(about(21).heading, std::string("Waiting in line"));
	CHECK_EQ(about(30).heading, std::string("Waiting for archive parts"));
	CHECK_EQ(about(24).heading, std::string("Finished"));
	CHECK_EQ(about(31).heading, std::string("Cancelled"));
	for (const dl::Item &it : items)
		if (!it.running)
			CHECK(!dl::explain(it).heading.empty() && !dl::explain(it).hint.empty());
}

// ---------- smart space: the drive prompt is what a job stopped for space does ----------

TEST(a_job_stopped_for_space_offers_another_drive_as_its_main_action) {
	const std::vector<dl::Item> items = dl::items_of(snapshot("jobs-full.json", "streams-mixed.json", 1000));
	const dl::Item &stopped = *find(items, 29);
	const std::vector<dl::Action> actions = dl::actions_for(stopped, true);
	const dl::Action *main = dl::primary_action(actions);
	CHECK(main != nullptr && main->kind == dl::ActionKind::Move);
	CHECK_EQ(main->label, std::string("Choose another drive"));
	// the same job without the folder picker (no way to pick): Retry is the main action, as before
	const std::vector<dl::Action> without_picker = dl::actions_for(stopped, false);
	const dl::Action *plain = dl::primary_action(without_picker);
	CHECK(plain != nullptr && plain->kind == dl::ActionKind::Resume);
	// a paused job keeps Resume as its main action and a plain "Choose another folder" beside it
	const dl::Item &paused = *find(items, 25);
	const std::vector<dl::Action> of_paused = dl::actions_for(paused, true);
	const dl::Action *p = dl::primary_action(of_paused);
	CHECK(p != nullptr && p->kind == dl::ActionKind::Resume);
}

TEST(a_job_stopped_for_space_carries_its_folder_and_what_moving_it_takes) {
	const dl::Item it = dl::job_item(parse("{\"id\":7,\"kind\":\"url\",\"state\":\"failed\",\"name\":\"Game/a.zip\",\"path\":\"/data/dl/Game/a.zip\","
	                                       "\"folder\":\"/data/dl\",\"total\":1000,\"done\":0,\"nospace\":true,\"need\":2500000000,\"largest\":4400000000}"));
	CHECK(it.nospace);
	CHECK_EQ(it.folder, std::string("/data/dl"));
	CHECK_EQ(it.need, int64_t(2500000000));
	CHECK_EQ(it.largest, int64_t(4400000000));   // the archive weighs 1000 bytes and holds a file of 4.4 GB
	// the request that moves it is the service's move, to the folder of the chosen drive
	const Request r = dl::request_for(it, dl::ActionKind::Move, "/mnt/usb0/dl");
	CHECK(r.post && r.path == "jobs/move");
	bool id = false, folder = false;
	for (const auto &f : r.form) {
		id |= f.first == "id" && f.second == "7";
		folder |= f.first == "folder" && f.second == "/mnt/usb0/dl";
	}
	CHECK(id && folder);
}

TEST(the_screens_question_focus_and_gate_keep_the_safe_button_first_and_one_question_at_a_time) {
	// the Downloads screen's confirmation: whenever a question opens, or another takes its place, the safe button has the pad
	QuestionFocus focus;
	CHECK(!focus.on_yes());
	focus.move_to(0);
	CHECK(focus.on_yes());
	focus.opened();                     // another question takes its place while the pad was on Delete
	CHECK(!focus.on_yes());
	CHECK_EQ(focus.index(), 1);
	focus.move_to(7);                   // nothing beyond the two buttons
	CHECK_EQ(focus.index(), 1);
	focus.move_to(-3);
	CHECK_EQ(focus.index(), 0);
	focus.opened(false);                // a question whose safe button is the first
	CHECK(focus.on_yes());
	// the question that asks what a deletion would take: one at a time, and nothing else opens meanwhile
	QuestionGate gate;
	CHECK(gate.may_open());
	CHECK(gate.begin_preview());
	CHECK(!gate.begin_preview());       // the last one is still being measured
	CHECK(!gate.may_open());            // no menu, no confirmation, no password keyboard, no folder picker
	CHECK(gate.previewing());
	CHECK(!gate.slow(1.0f));            // a quick answer says nothing
	CHECK(gate.slow(0.6f));             // a slow one says so, once
	CHECK(!gate.slow(5.0f));
	gate.end_preview();
	CHECK(gate.may_open());
	CHECK(!gate.slow(10.0f));           // nothing is out any more
	CHECK(gate.begin_preview());        // the next one starts the count again
	CHECK(!gate.slow(1.0f));
	gate.end_preview();
	// its answer opens its question only when no other one is open
	CHECK(QuestionGate::may_show(false));
	CHECK(!QuestionGate::may_show(true));
}

TEST(registration_and_image_jobs_cannot_be_moved_or_deleted_as_downloads) {
	auto saved = dl::job_item(parse(R"({"id":8,"state":"failed","image_install":true,"image_saved":true,"name":"Example.ffpfsc"})"));
	auto actions = dl::actions_for(saved, true, true);
	CHECK_EQ(actions.size(), size_t(1));
	CHECK(actions.front().kind == dl::ActionKind::Resume);
	CHECK(!dl::can_delete_files(saved));
	auto done = dl::job_item(parse(R"({"id":8,"state":"done","complete":true,"image_install":true,"image_saved":true})"));
	CHECK_EQ(done.label, "Registered");
	actions = dl::actions_for(done, true, true);
	CHECK_EQ(actions.size(), size_t(1));
	CHECK(actions.front().kind == dl::ActionKind::Remove);
	auto paused = dl::job_item(parse(R"({"id":8,"state":"paused","image_install":true})"));
	for (const auto &a : dl::actions_for(paused, true, false))
		CHECK(a.kind == dl::ActionKind::Cancel || a.kind == dl::ActionKind::Resume);
}

TEST(queue_order_is_only_offered_for_waiting_downloads) {
	auto item = dl::job_item(parse(R"({"id":94,"state":"queued"})"));
	for (auto k : {dl::ActionKind::QueueTop, dl::ActionKind::QueueUp, dl::ActionKind::QueueDown}) {
		auto actions = dl::actions_for(item, true);
		CHECK(std::any_of(actions.begin(), actions.end(), [k](const auto &a){ return a.kind == k; }));
		auto r = dl::request_for(item, k);
		CHECK(r.post && r.path == "jobs/order");
		CHECK_EQ(encode_form(r.form), std::string("id=94&to=") + (k == dl::ActionKind::QueueTop ? "top" : k == dl::ActionKind::QueueUp ? "up" : "down"));
		auto active = dl::job_item(parse(R"({"id":94,"state":"downloading"})"));
		actions = dl::actions_for(active, true);
		CHECK(std::none_of(actions.begin(), actions.end(), [k](const auto &a){ return a.kind == k; }));
	}
}
TEST_MAIN()
