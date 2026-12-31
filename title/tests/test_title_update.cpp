// The title's own update (Task 9): the words and phases the service's answers become, the polling, the refusals and the
// failure paths. Scripted service, no GPU and no network.
#include "check.hpp"
#include "client.hpp"
#include "source.hpp"
#include "title_update.hpp"
#include "update_prompt.hpp"

#include <functional>
#include <string>
#include <vector>

using namespace dm;

namespace {

FixedSource::Answer reply(int status, const std::string &body) {
	HttpResponse r;
	r.status = status;
	r.body = body;
	r.connected = true;
	FixedSource::Answer a;
	a.reply = interpret(r);
	return a;
}

FixedSource::Answer no_answer() {
	HttpResponse r;
	r.error = "Connection refused";
	FixedSource::Answer a;
	a.reply = interpret(r);
	return a;
}

std::string info_json(const std::string &phase, bool running, bool newer, bool available, int64_t done = 0, int64_t total = 0, const std::string &error = "",
                      const std::string &check_error = "", bool asset = true, const std::string &installed = "2.0.0", const std::string &latest = "2.1.0") {
	return "{\"ok\":true,\"title_id\":\"PPSA98476\",\"installed\":\"" + installed + "\",\"latest\":\"" + latest + "\",\"tag\":\"v" + latest + "\",\"newer\":" +
	       (newer ? "true" : "false") + ",\"asset\":" + (asset ? "true" : "false") + ",\"checksum\":" + (asset ? "true" : "false") + ",\"available\":" +
	       (available ? "true" : "false") + ",\"size\":30000000,\"check_error\":\"" + check_error + "\",\"running\":" + (running ? "true" : "false") +
	       ",\"phase\":\"" + phase + "\",\"done\":" + std::to_string(done) + ",\"total\":" + std::to_string(total) + ",\"error\":\"" + error + "\",\"warning\":\"\",\"version\":\"\"}";
}

// A service that holds what GET title/update answers and what POST title/update does
struct Rig {
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(Snapshot());
	ResultRouter router{*source};
	ServiceTitleUpdater updater{router, "2.0.0"};
	std::string info = info_json("idle", false, true, true);
	std::string post_reply;      // empty: answers like GET
	int post_status = 200;
	bool silent = false;         // does not answer
	std::vector<std::string> paths;
	int posts = 0;

	Rig() {
		source->respond([this](const Request &r) -> std::optional<FixedSource::Answer> {
			if (r.path.compare(0, 12, "title/update") != 0)
				return std::nullopt;
			paths.push_back((r.post ? "POST " : "GET ") + r.path);
			if (silent)
				return no_answer();
			if (r.post) {
				posts++;
				return reply(post_status, post_reply.empty() ? info : post_reply);
			}
			return reply(200, info);
		});
	}
	void run(double seconds, double dt = 0.05) {
		for (double t = 0; t < seconds; t += dt) {
			source->tick(dt);
			router.pump();
			updater.update(dt);
		}
	}
	int count(const std::string &what) const {
		int n = 0;
		for (const std::string &p : paths)
			if (p == what)
				n++;
		return n;
	}
};

} // namespace

TEST(the_service_answer_is_read_with_defaults) {
	const TitleUpdateInfo i = parse_title_update(json::parse(info_json("waiting_for_title_exit", true, true, true, 5, 10)).value);
	CHECK(i.ok);
	CHECK_EQ(i.installed, "2.0.0");
	CHECK_EQ(i.latest, "2.1.0");
	CHECK(i.newer && i.available && i.running && i.asset && i.checksum);
	CHECK_EQ(i.phase, "waiting_for_title_exit");
	CHECK_EQ(i.done, static_cast<int64_t>(5));
	CHECK_EQ(i.total, static_cast<int64_t>(10));
	const TitleUpdateInfo d = parse_title_update(json::parse("{}").value);
	CHECK(d.ok);
	CHECK_EQ(d.phase, "idle");
	CHECK(!d.available && !d.running);
	CHECK(!parse_title_update(json::parse("[1]").value).ok);
}

TEST(a_newer_title_is_offered_in_plain_words) {
	Rig r;
	CHECK(r.updater.state().phase == TitleUpdatePhase::Idle || r.updater.state().phase == TitleUpdatePhase::Unavailable);
	r.updater.check(CheckKind::Asked);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Checking);   // at once: nothing waits for the service
	CHECK(r.updater.state().busy());
	r.run(0.5);
	const TitleUpdateState s = r.updater.state();
	CHECK(s.phase == TitleUpdatePhase::Available);
	CHECK_EQ(s.headline, "Debrid Manager 2.1.0 is available");
	CHECK_EQ(s.pill, "Update now");
	CHECK(s.can_install());
	CHECK(s.can_check());
	CHECK(!s.busy());
	CHECK(s.text.find("You have 2.0.0") != std::string::npos);
	CHECK_EQ(r.updater.take_announcement(), "Update available: Debrid Manager 2.1.0");
	CHECK_EQ(r.updater.take_announcement(), "");
	CHECK_EQ(r.paths.front(), "GET title/update?fresh=1");
}

TEST(the_check_at_the_start_asks_github_again_and_makes_no_announcement) {
	// a service that has been running for hours answers from its 6-hour cache unless it is asked afresh
	Rig r;
	r.updater.check(CheckKind::AtStart);
	r.run(0.5);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Available);
	CHECK_EQ(r.updater.take_announcement(), "");
	CHECK_EQ(r.paths.front(), "GET title/update?fresh=1");

	Rig current;
	current.info = info_json("idle", false, false, false, 0, 0, "", "", true, "2.1.0", "2.1.0");
	current.updater.check(CheckKind::AtStart);
	current.run(0.5);
	CHECK(current.updater.state().phase == TitleUpdatePhase::UpToDate);
	CHECK_EQ(current.updater.take_announcement(), "");

	Rig down;
	down.silent = true;
	down.updater.check(CheckKind::AtStart);
	down.run(0.5);
	CHECK(down.updater.state().phase == TitleUpdatePhase::Failed);
	CHECK_EQ(down.updater.take_announcement(), "");
}

TEST(up_to_date_blocked_and_failed_checks) {
	Rig up;
	up.info = info_json("idle", false, false, false, 0, 0, "", "", true, "2.1.0", "2.1.0");
	up.updater.check(CheckKind::Asked);
	up.run(0.5);
	CHECK(up.updater.state().phase == TitleUpdatePhase::UpToDate);
	CHECK_EQ(up.updater.state().headline, "Debrid Manager is up to date");
	CHECK(!up.updater.state().can_install());
	CHECK(up.updater.state().tone == UpdateTone::Good);
	CHECK_EQ(up.updater.take_announcement(), "Debrid Manager is up to date (2.1.0)");

	Rig blocked;   // a newer title is out, but its release has no package
	blocked.info = info_json("idle", false, true, false, 0, 0, "", "", false);
	blocked.updater.check(CheckKind::Asked);
	blocked.run(0.5);
	CHECK(blocked.updater.state().phase == TitleUpdatePhase::Blocked);
	CHECK(!blocked.updater.state().can_install());
	CHECK(blocked.updater.state().text.find("no title package") != std::string::npos);

	Rig nocheck;   // the release has the package but GitHub could not be asked
	nocheck.info = "{\"ok\":true,\"installed\":\"2.0.0\",\"latest\":\"\",\"newer\":false,\"asset\":false,\"available\":false,\"check_error\":\"GitHub refused for now (rate limit), try later\",\"phase\":\"idle\"}";
	nocheck.updater.check(CheckKind::Asked);
	nocheck.run(0.5);
	CHECK(nocheck.updater.state().phase == TitleUpdatePhase::Failed);
	CHECK_EQ(nocheck.updater.state().headline, "Could not check for updates");
	CHECK(nocheck.updater.state().text.find("rate limit") != std::string::npos);
	CHECK(!nocheck.updater.state().can_install());
	CHECK_EQ(nocheck.updater.state().pill, "Check now");

	Rig down;
	down.silent = true;
	down.updater.check(CheckKind::Asked);
	down.run(0.5);
	CHECK(down.updater.state().phase == TitleUpdatePhase::Failed);
	CHECK(down.updater.state().text.find("the service did not answer") != std::string::npos);
	CHECK(down.updater.state().can_check());
}

TEST(update_now_walks_the_phases_and_ends_at_the_close_prompt) {
	Rig r;
	r.updater.check(CheckKind::Asked);
	r.run(0.5);
	r.post_reply = info_json("downloading", true, true, true, 0, 0);
	r.updater.install();
	CHECK(r.updater.state().phase == TitleUpdatePhase::Downloading);   // at once
	CHECK(r.updater.state().busy());
	CHECK(!r.updater.state().can_install());   // a second press does nothing
	r.updater.install();
	r.run(0.3);
	CHECK_EQ(r.posts, 1);

	r.info = info_json("downloading", true, true, true, 10000000, 30000000);
	r.run(1.2);
	TitleUpdateState s = r.updater.state();
	CHECK(s.phase == TitleUpdatePhase::Downloading);
	CHECK_EQ(s.headline, "Updating to Debrid Manager 2.1.0");
	CHECK(s.progress > 0.32f && s.progress < 0.35f);
	CHECK(s.text.find("Downloading the update.") != std::string::npos);
	CHECK(s.text.find(" of ") != std::string::npos);
	CHECK_EQ(s.pill, "Updating...");
	CHECK(!s.pill_enabled);

	r.info = info_json("verifying", true, true, true);
	r.run(1.2);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Verifying);
	CHECK(r.updater.state().progress < 0.0f);

	r.info = info_json("staging", true, true, true, 15000000, 30000000);
	r.run(1.2);
	s = r.updater.state();
	CHECK(s.phase == TitleUpdatePhase::Unpacking);
	CHECK(s.progress > 0.49f && s.progress < 0.51f);
	CHECK(s.text.find("Preparing the new version.") != std::string::npos);

	r.info = info_json("waiting_for_title_exit", true, true, true);
	r.run(1.2);
	s = r.updater.state();
	CHECK(s.phase == TitleUpdatePhase::WaitingForClose);
	CHECK(s.close_prompt());
	CHECK_EQ(s.headline, "Close Debrid Manager to finish the update");
	CHECK_EQ(s.pill, "Close");
	CHECK(s.pill_enabled);
	CHECK(s.tone == UpdateTone::Warning);
	CHECK(s.text.find("opens again by itself") != std::string::npos);
	CHECK_EQ(r.updater.take_announcement(), "The update is ready. Close Debrid Manager to finish it.");

	r.info = info_json("installing", true, true, true);
	r.run(1.2);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Installing);
	r.info = info_json("rescanning", true, true, true);
	r.run(1.2);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Finishing);
	r.info = info_json("done", false, false, false, 0, 0, "", "", true, "2.1.0", "2.1.0");
	r.run(1.2);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Done);
	CHECK(r.updater.state().tone == UpdateTone::Good);
	CHECK_EQ(r.updater.state().headline, "Debrid Manager 2.1.0 is installed");
	// nothing more is asked once it is over
	const size_t asked = r.paths.size();
	r.run(3.0);
	CHECK_EQ(r.paths.size(), asked);
}

TEST(progress_is_polled_once_a_second_without_asking_github_and_never_two_at_a_time) {
	Rig r;
	r.updater.check(CheckKind::Asked);
	r.run(0.5);
	r.post_reply = info_json("downloading", true, true, true);
	r.info = r.post_reply;
	r.updater.install();
	r.run(10.5);
	CHECK(r.count("GET title/update?cached=1") >= 9 && r.count("GET title/update?cached=1") <= 11);
	CHECK_EQ(r.count("GET title/update?fresh=1"), 1);   // only the first check asked GitHub
	// a service that is slow to answer is not asked again meanwhile
	Rig slow;
	slow.updater.check(CheckKind::Asked);
	slow.run(0.5);
	slow.post_reply = info_json("downloading", true, true, true);
	slow.updater.install();
	slow.run(0.2);
	slow.silent = false;
	int before = static_cast<int>(slow.paths.size());
	slow.source->respond([&](const Request &req) -> std::optional<FixedSource::Answer> {
		if (!req.post && req.path == "title/update?cached=1") {
			slow.paths.push_back("GET " + req.path);
			FixedSource::Answer a = reply(200, info_json("downloading", true, true, true));
			a.delay = 3.0;
			return a;
		}
		return std::nullopt;
	});
	slow.run(5.0);
	CHECK(static_cast<int>(slow.paths.size()) - before <= 3);
}

TEST(a_refusal_and_a_failed_job_say_why_and_allow_another_try) {
	Rig refused;
	refused.updater.check(CheckKind::Asked);
	refused.run(0.5);
	refused.post_status = 409;
	refused.post_reply = "{\"ok\":false,\"error\":\"The release has no checksum for the title package, so it was not installed.\"}";
	refused.updater.install();
	refused.run(0.5);
	TitleUpdateState s = refused.updater.state();
	CHECK(s.phase == TitleUpdatePhase::Failed);
	CHECK_EQ(s.headline, "The title update did not finish");
	CHECK(s.text.find("no checksum") != std::string::npos);
	CHECK(s.tone == UpdateTone::Bad);
	CHECK(!refused.updater.take_announcement().empty());
	// a refusal is final until something changes: only checking again is offered
	CHECK(!s.can_install());
	CHECK_EQ(s.pill, "Check now");
	CHECK(s.can_check());

	Rig r;
	r.updater.check(CheckKind::Asked);
	r.run(0.5);
	r.post_reply = info_json("downloading", true, true, true);
	r.updater.install();
	r.run(0.3);
	r.info = info_json("failed", false, true, true, 0, 0, "The title package does not match its checksum, so it was not installed.");
	r.run(1.2);
	s = r.updater.state();
	CHECK(s.phase == TitleUpdatePhase::Failed);
	CHECK_EQ(s.text, "The title package does not match its checksum, so it was not installed.");
	CHECK_EQ(s.pill, "Try again");
	CHECK(s.can_install());
	CHECK(s.can_check());
	CHECK(!s.busy());
	CHECK_EQ(r.updater.take_announcement(), "The title package does not match its checksum, so it was not installed.");
	// try again starts a new job
	r.info = info_json("downloading", true, true, true, 1, 10);
	r.post_reply = r.info;
	r.updater.install();
	r.run(0.3);
	CHECK_EQ(r.posts, 2);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Downloading);
}

TEST(a_service_that_stops_answering_ends_the_wait) {
	Rig r;
	r.updater.check(CheckKind::Asked);
	r.run(0.5);
	r.post_reply = info_json("downloading", true, true, true);
	r.info = r.post_reply;
	r.updater.install();
	r.run(1.5);
	r.silent = true;
	r.run(6.0);
	CHECK(r.updater.state().busy());   // a few misses are tolerated
	r.run(10.0);
	CHECK(r.updater.state().phase == TitleUpdatePhase::Failed);
	CHECK(r.updater.state().text.find("stopped answering") != std::string::npos);
	CHECK(r.updater.state().can_install());
}

TEST(a_job_the_title_did_not_start_is_not_shown_as_done_or_failed) {
	// the service still says "done" or "failed" from an earlier run: this run shows the real state of the title
	Rig done;
	done.info = info_json("done", false, false, false, 0, 0, "", "", true, "2.1.0", "2.1.0");
	done.updater.check(CheckKind::AtStart);
	done.run(0.5);
	CHECK(done.updater.state().phase == TitleUpdatePhase::UpToDate);
	Rig failed;
	failed.info = info_json("failed", false, true, true, 0, 0, "old news");
	failed.updater.check(CheckKind::AtStart);
	failed.run(0.5);
	CHECK(failed.updater.state().phase == TitleUpdatePhase::Available);
	// a job that runs when the title opens is adopted: the card follows it
	Rig busy;
	busy.info = info_json("waiting_for_title_exit", true, true, true);
	busy.updater.check(CheckKind::AtStart);
	busy.run(0.5);
	CHECK(busy.updater.state().phase == TitleUpdatePhase::WaitingForClose);
	busy.info = info_json("done", false, false, false, 0, 0, "", "", true, "2.1.0", "2.1.0");
	busy.run(1.2);
	CHECK(busy.updater.state().phase == TitleUpdatePhase::Done);
}

TEST(nothing_happens_when_it_should_not) {
	Rig r;
	r.updater.install();   // not checked yet: nothing to install
	r.run(0.3);
	CHECK_EQ(r.posts, 0);
	r.updater.check(CheckKind::Asked);
	r.run(0.5);
	r.updater.check(CheckKind::Asked);
	r.updater.check(CheckKind::Asked);   // while one is out, or after it, a check is a new request only when idle
	r.run(0.5);
	CHECK(r.count("GET title/update?fresh=1") <= 2);
	PlaceholderTitleUpdater p;
	CHECK(p.state().phase == TitleUpdatePhase::Unavailable);
	CHECK(!p.state().can_install() && !p.state().can_check());
	p.check();
	p.install();
	CHECK(p.state().phase == TitleUpdatePhase::Unavailable);
	CHECK_EQ(format_progress(5, 0), "");
}

// ---------- the question at the start ----------

namespace {

using Event = UpdatePrompt::Event;
using Pad = UpdatePrompt::Pad;

TitleUpdateState in_phase(TitleUpdatePhase phase) {
	TitleUpdateState s;
	s.phase = phase;
	s.installable = phase == TitleUpdatePhase::Available;
	return s;
}

// A prompt that has just opened, past the moment in which it takes no answer
UpdatePrompt opened_prompt() {
	UpdatePrompt p;
	p.begin();
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::Opened);
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 1.0f) == Event::None);
	return p;
}

} // namespace

TEST(the_prompt_opens_once_when_the_check_at_the_start_finds_an_update) {
	UpdatePrompt p;
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::None);   // no check was made
	CHECK(!p.open());
	p.begin();
	CHECK(p.step(in_phase(TitleUpdatePhase::Checking), true, Pad{}, 0.016f) == Event::None);
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::Opened);
	CHECK(p.open());
	CHECK_EQ(p.focus(), 0);   // Update now
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.5f) == Event::None);   // it opens once
	Pad back;
	back.back = true;
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, back, 0.016f) == Event::Later);
	CHECK(!p.open());
	// not again in this run, whatever a later check finds
	p.begin();
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::None);
	CHECK(!p.open());
}

TEST(the_prompt_waits_until_nothing_else_is_open) {
	UpdatePrompt p;
	p.begin();
	for (int i = 0; i < 100; i++)
		CHECK(p.step(in_phase(TitleUpdatePhase::Available), false, Pad{}, 0.016f) == Event::None);   // What's new, a sign-in, the startup screen
	CHECK(!p.open());
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::Opened);
}

TEST(the_prompt_stays_away_when_there_is_nothing_to_install) {
	for (const TitleUpdatePhase phase : {TitleUpdatePhase::UpToDate, TitleUpdatePhase::Blocked, TitleUpdatePhase::Failed, TitleUpdatePhase::Downloading,
	                                     TitleUpdatePhase::WaitingForClose}) {
		UpdatePrompt p;
		p.begin();
		CHECK(p.step(in_phase(phase), true, Pad{}, 0.016f) == Event::None);
		// and a check the user makes later, in Settings, does not bring it up
		CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::None);
		CHECK(!p.open());
	}
}

TEST(the_prompt_answers_update_now_or_not_now) {
	const TitleUpdateState available = in_phase(TitleUpdatePhase::Available);
	Pad cross, right, left;
	cross.confirm = right.right = left.left = true;

	UpdatePrompt yes = opened_prompt();
	CHECK(yes.step(available, true, cross, 0.016f) == Event::Update);
	CHECK(!yes.open());

	UpdatePrompt no = opened_prompt();
	CHECK(no.step(available, true, left, 0.016f) == Event::None);    // already the leftmost
	CHECK(no.step(available, true, right, 0.016f) == Event::Moved);
	CHECK_EQ(no.focus(), 1);
	CHECK(no.step(available, true, right, 0.016f) == Event::None);
	CHECK(no.step(available, true, cross, 0.016f) == Event::Later);
	CHECK(!no.open());

	UpdatePrompt again = opened_prompt();
	again.step(available, true, right, 0.016f);
	CHECK(again.step(available, true, left, 0.016f) == Event::Moved);
	CHECK(again.step(available, true, cross, 0.016f) == Event::Update);
}

TEST(a_press_meant_for_the_screen_behind_does_not_answer_the_prompt) {
	const TitleUpdateState available = in_phase(TitleUpdatePhase::Available);
	Pad cross, back;
	cross.confirm = back.back = true;
	UpdatePrompt p;
	p.begin();
	CHECK(p.step(available, true, cross, 0.016f) == Event::Opened);   // pressed in the frame it opened
	CHECK(p.step(available, true, cross, 0.1f) == Event::None);
	CHECK(p.step(available, true, back, 0.1f) == Event::None);
	CHECK(p.open());
	CHECK(p.step(available, true, Pad{}, 0.5f) == Event::None);
	CHECK(p.step(available, true, cross, 0.016f) == Event::Update);
}

TEST(the_prompt_goes_when_the_service_does) {
	UpdatePrompt p = opened_prompt();
	p.dismiss();
	CHECK(!p.open());
	CHECK(p.step(in_phase(TitleUpdatePhase::Available), true, Pad{}, 0.016f) == Event::None);
	CHECK(!p.open());
}

int main() { return check::run_all(); }
