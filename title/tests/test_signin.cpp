// The device-code sign-in: start, poll every two seconds, success, failure, cancel, a service that stops answering, and
// answers that arrive after the user cancelled.
#include "check.hpp"
#include "signin.hpp"

#include <functional>

using namespace dm;

namespace {

FixedSource::Answer reply(int status, const std::string &body, double delay = 0.0) {
	HttpResponse r;
	r.status = status;
	r.body = body;
	r.connected = true;
	FixedSource::Answer a;
	a.reply = interpret(r);
	a.delay = delay;
	return a;
}

const char *kWaiting = R"({"ok":true,"provider":"torbox","phase":"waiting","user_code":"KQ7M-2XD9","verification_url":"https://tor.box/link?code=KQ7M2XD9","message":"","available":true,"logged_in":false})";
const char *kStarting = R"({"ok":true,"provider":"torbox","phase":"starting","user_code":"","verification_url":"","message":"","available":true,"logged_in":false})";
const char *kIdleLoggedIn = R"({"ok":true,"provider":"torbox","phase":"idle","user_code":"","verification_url":"","message":"","available":true,"logged_in":true})";
const char *kIdle = R"({"ok":true,"provider":"torbox","phase":"idle","user_code":"","verification_url":"","message":"","available":true,"logged_in":false})";
const char *kFailed = R"({"ok":true,"provider":"torbox","phase":"failed","user_code":"","verification_url":"","message":"The code expired before it was approved.","available":true,"logged_in":false})";

const char *kWaitingAgain = R"({"ok":true,"provider":"torbox","phase":"waiting","user_code":"KQ7M-2XD9","verification_url":"https://tor.box/link","message":"","available":true,"logged_in":true,"finished":false})";
const char *kFinished = R"({"ok":true,"provider":"torbox","phase":"idle","user_code":"","verification_url":"","message":"","available":true,"logged_in":true,"finished":true})";
const char *kNotSaved = R"({"ok":true,"provider":"torbox","phase":"idle","user_code":"","verification_url":"","message":"signed in, but the key could not be saved: is /data writable?","available":true,"logged_in":false,"finished":false})";

struct Rig {
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(Snapshot());
	ResultRouter router{*source};
	SigninFlow flow{router, "torbox"};
	// what GET signin answers, by how many polls came before
	std::function<std::optional<FixedSource::Answer>(int)> on_poll = [](int) { return std::optional<FixedSource::Answer>(reply(200, kWaiting)); };
	std::function<std::optional<FixedSource::Answer>()> on_start = [] { return std::optional<FixedSource::Answer>(reply(200, kWaiting)); };
	int polls = 0, starts = 0, cancels = 0;

	Rig() {
		source->respond([this](const Request &r) -> std::optional<FixedSource::Answer> {
			if (r.post && r.path == "signin") {
				starts++;
				return on_start();
			}
			if (r.post && r.path == "signin/cancel") {
				cancels++;
				return reply(200, R"({"ok":true})");
			}
			if (!r.post && r.path.compare(0, 6, "signin") == 0)
				return on_poll(polls++);
			return std::nullopt;
		});
	}
	void run(double seconds, double dt = 0.05) {
		for (double t = 0; t < seconds; t += dt) {
			source->tick(dt);
			router.pump();
			flow.update(dt);
		}
	}
};

} // namespace

TEST(starting_asks_the_service_and_shows_the_code_it_returns) {
	Rig r;
	CHECK(r.flow.view().phase == SigninPhase::Idle);
	r.flow.start();
	CHECK(r.flow.view().phase == SigninPhase::Starting);
	CHECK(r.flow.active());
	r.run(0.1);
	CHECK_EQ(r.starts, 1);
	CHECK(r.flow.view().phase == SigninPhase::Waiting);
	CHECK_EQ(r.flow.view().user_code, "KQ7M-2XD9");
	CHECK_EQ(r.flow.view().address, "https://tor.box/link?code=KQ7M2XD9");
	// the requests: provider in the form, as the web page sends it
	CHECK(r.source->submitted[0].post);
	CHECK_EQ(r.source->submitted[0].path, "signin");
	CHECK_EQ(r.source->submitted[0].form.size(), static_cast<size_t>(1));
	CHECK_EQ(r.source->submitted[0].form[0].second, "torbox");
}

TEST(a_waiting_code_is_polled_every_two_seconds) {
	Rig r;
	r.flow.start();
	r.run(0.1);
	CHECK_EQ(r.polls, 0);
	r.run(2.2);
	CHECK_EQ(r.polls, 1);
	r.run(2.0);
	CHECK_EQ(r.polls, 2);
	r.run(4.0);
	CHECK_EQ(r.polls, 4);
	CHECK(r.flow.view().phase == SigninPhase::Waiting);
	CHECK_EQ(r.source->submitted[1].path, "signin?provider=torbox");
	CHECK(!r.source->submitted[1].post);
}

TEST(approval_ends_in_success_once) {
	Rig r;
	r.on_poll = [](int n) { return std::optional<FixedSource::Answer>(reply(200, n < 2 ? kWaiting : kIdleLoggedIn)); };
	r.flow.start();
	r.run(7.0);
	CHECK(r.flow.view().phase == SigninPhase::Success);
	CHECK(!r.flow.active());
	CHECK(r.flow.take_success());
	CHECK(!r.flow.take_success());
	// no more polls after it finished
	const int polls = r.polls;
	r.run(6.0);
	CHECK_EQ(r.polls, polls);
	// the code is gone from the view once it is in (it is not needed any more)
	r.flow.reset();
	CHECK(r.flow.view().phase == SigninPhase::Idle);
	CHECK_EQ(r.flow.view().user_code, "");
}

TEST(signing_in_again_succeeds_only_when_this_sign_in_finished) {
	Rig r;
	r.on_start = [] { return std::optional<FixedSource::Answer>(reply(200, kWaitingAgain)); };
	r.on_poll = [](int n) { return std::optional<FixedSource::Answer>(reply(200, n < 2 ? kWaitingAgain : kFinished)); };
	r.flow.start();
	r.run(3.0);   // one poll: a key is stored, the old one
	CHECK_EQ(r.polls, 1);
	CHECK(r.flow.view().phase == SigninPhase::Waiting);
	CHECK_EQ(r.flow.view().user_code, "KQ7M-2XD9");
	CHECK(!r.flow.take_success());
	r.run(4.0);
	CHECK(r.flow.view().phase == SigninPhase::Success);
	CHECK(r.flow.take_success());
}

TEST(a_key_that_could_not_be_saved_is_said) {
	Rig r;
	r.on_poll = [](int) { return std::optional<FixedSource::Answer>(reply(200, kNotSaved)); };
	r.flow.start();
	r.run(3.0);
	CHECK(r.flow.view().phase == SigninPhase::Failed);
	CHECK_EQ(r.flow.view().message, "signed in, but the key could not be saved: is /data writable?");
}

TEST(a_provider_that_says_no_shows_why) {
	Rig r;
	r.on_poll = [](int) { return std::optional<FixedSource::Answer>(reply(200, kFailed)); };
	r.flow.start();
	r.run(3.0);
	CHECK(r.flow.view().phase == SigninPhase::Failed);
	CHECK_EQ(r.flow.view().message, "The code expired before it was approved.");
	CHECK_EQ(r.flow.view().user_code, "");
	CHECK(!r.flow.take_success());
	CHECK(!r.flow.active());
}

TEST(a_refused_start_shows_the_services_words) {
	Rig r;
	r.on_start = [] { return std::optional<FixedSource::Answer>(reply(400, R"({"ok":false,"error":"Premiumize cannot be signed in to in this build"})")); };
	r.flow.start();
	r.run(0.2);
	CHECK(r.flow.view().phase == SigninPhase::Failed);
	CHECK_EQ(r.flow.view().message, "Premiumize cannot be signed in to in this build");
}

TEST(a_service_that_does_not_answer_the_start_is_said_plainly) {
	Rig r;
	r.on_start = [] {
		HttpResponse h;
		h.connected = false;
		h.error = "connection refused";
		FixedSource::Answer a;
		a.reply = interpret(h);
		return std::optional<FixedSource::Answer>(a);
	};
	r.flow.start();
	r.run(0.2);
	CHECK(r.flow.view().phase == SigninPhase::Failed);
	CHECK(r.flow.view().message.find("did not answer") != std::string::npos);
}

TEST(cancel_closes_at_once_and_tells_the_service) {
	Rig r;
	r.flow.start();
	r.run(0.5);
	r.flow.cancel();
	CHECK(r.flow.view().phase == SigninPhase::Idle);
	CHECK_EQ(r.flow.view().user_code, "");
	r.run(0.3);
	CHECK_EQ(r.cancels, 1);
	CHECK(r.source->submitted.back().post);
	CHECK_EQ(r.source->submitted.back().path, "signin/cancel");
	// and no poll goes on afterwards
	const int polls = r.polls;
	r.run(6.0);
	CHECK_EQ(r.polls, polls);
}

TEST(an_answer_that_arrives_after_cancel_is_dropped) {
	Rig r;
	r.on_start = [] { return std::optional<FixedSource::Answer>(reply(200, kWaiting, 1.0)); };   // slow start
	r.flow.start();
	r.run(0.2);
	r.flow.cancel();
	r.run(2.0);
	CHECK(r.flow.view().phase == SigninPhase::Idle);
	CHECK_EQ(r.flow.view().user_code, "");
	// a poll in flight when the user started again belongs to the old sign-in too
	Rig s;
	s.on_poll = [](int n) { return std::optional<FixedSource::Answer>(reply(200, kIdleLoggedIn, n == 0 ? 1.0 : 0.0)); };
	s.flow.start();
	s.run(2.3);
	s.flow.cancel();
	s.on_poll = [](int) { return std::optional<FixedSource::Answer>(reply(200, kWaiting)); };
	s.flow.start();
	s.run(2.0);
	CHECK(!s.flow.take_success());
	CHECK(s.flow.view().phase == SigninPhase::Waiting);
}

TEST(the_service_stopping_a_sign_in_without_a_key_closes_the_card) {
	Rig r;
	r.on_poll = [](int n) { return std::optional<FixedSource::Answer>(reply(200, n == 0 ? kWaiting : kIdle)); };
	r.flow.start();
	r.run(6.0);
	CHECK(r.flow.view().phase == SigninPhase::Idle);
	CHECK(!r.flow.take_success());
}

TEST(polls_that_fail_keep_waiting_for_a_while_then_give_up) {
	Rig r;
	r.on_poll = [](int) {
		HttpResponse h;
		h.connected = false;
		h.error = "connection refused";
		FixedSource::Answer a;
		a.reply = interpret(h);
		return std::optional<FixedSource::Answer>(a);
	};
	r.flow.start();
	r.run(6.0);
	CHECK(r.flow.view().phase == SigninPhase::Waiting);   // as the web page: a missed poll is not an error
	CHECK_EQ(r.flow.view().user_code, "KQ7M-2XD9");
	r.run(20.0);
	CHECK(r.flow.view().phase == SigninPhase::Failed);
	CHECK(r.flow.view().message.find("stopped answering") != std::string::npos);
}

TEST(a_service_that_is_still_fetching_the_code_is_polled_sooner) {
	Rig r;
	r.on_start = [] { return std::optional<FixedSource::Answer>(reply(200, kStarting)); };
	r.on_poll = [](int n) { return std::optional<FixedSource::Answer>(reply(200, n < 1 ? kStarting : kWaiting)); };
	r.flow.start();
	r.run(0.2);
	CHECK(r.flow.view().phase == SigninPhase::Starting);
	r.run(2.0);
	CHECK(r.flow.view().phase == SigninPhase::Waiting);
	CHECK(r.polls >= 2);
}

TEST(a_sign_in_the_service_already_runs_is_picked_up) {
	Rig r;
	r.flow.look();
	r.run(0.2);
	CHECK(r.flow.view().phase == SigninPhase::Waiting);
	CHECK_EQ(r.flow.view().user_code, "KQ7M-2XD9");
	// an idle service leaves the card closed
	Rig s;
	s.on_poll = [](int) { return std::optional<FixedSource::Answer>(reply(200, kIdle)); };
	s.flow.look();
	s.run(0.2);
	CHECK(s.flow.view().phase == SigninPhase::Idle);
}

TEST(the_reply_is_read_with_defaults) {
	const SigninReply d = parse_signin(json::parse("{}").value);
	CHECK(d.ok);
	CHECK_EQ(d.phase, "idle");
	CHECK(d.available);
	CHECK(!d.logged_in);
	CHECK(!parse_signin(json::parse("[]").value).ok);
}

TEST_MAIN()
