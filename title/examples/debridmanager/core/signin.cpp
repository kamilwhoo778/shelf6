#include "signin.hpp"

namespace dm {

SigninReply parse_signin(const json::Value &doc) {
	SigninReply r;
	r.ok = doc.is_object() && doc.flag("ok", true);
	r.phase = doc.str("phase", "idle");
	r.user_code = doc.str("user_code");
	r.address = doc.str("verification_url");
	r.message = doc.str("message");
	r.available = doc.flag("available", true);
	r.logged_in = doc.flag("logged_in");
	r.finished = doc.flag("finished", r.logged_in);
	return r;
}

void SigninFlow::start() {
	const uint64_t epoch = ++epoch_;
	view_ = SigninView();
	view_.phase = SigninPhase::Starting;
	success_ = false;
	polling_ = false;
	misses_ = 0;
	until_poll_ = kStartingPollSeconds;
	router_.submit(api::signin_start(provider_), [this, epoch](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		if (!r.reply.ok) {
			fail(r.reply.unreachable ? "The Debrid Manager service did not answer. Try again in a moment." : r.reply.error);
			return;
		}
		apply(parse_signin(r.reply.json), true);
	});
}

void SigninFlow::cancel() {
	++epoch_;
	view_ = SigninView();
	success_ = false;
	polling_ = false;
	router_.submit(api::signin_cancel(provider_), [](const ActionResult &) {});
}

void SigninFlow::reset() {
	++epoch_;
	view_ = SigninView();
	success_ = false;
	polling_ = false;
}

void SigninFlow::look() {
	if (view_.phase != SigninPhase::Idle || polling_)
		return;
	poll();
}

bool SigninFlow::take_success() {
	const bool s = success_;
	success_ = false;
	return s;
}

void SigninFlow::update(double dt) {
	if (!active() || polling_)
		return;
	until_poll_ -= dt;
	if (until_poll_ <= 0.0)
		poll();
}

void SigninFlow::poll() {
	const uint64_t epoch = epoch_;
	polling_ = true;
	router_.submit(api::signin_status(provider_), [this, epoch](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		polling_ = false;
		if (!r.reply.ok) {
			// The service did not answer (it may be busy): keep waiting, as the web page does
			until_poll_ = kPollSeconds;
			if (++misses_ >= 8 && active())
				fail("The Debrid Manager service stopped answering. Try again.");
			return;
		}
		misses_ = 0;
		apply(parse_signin(r.reply.json), false);
	});
}

void SigninFlow::apply(const SigninReply &reply, bool from_start) {
	view_.polls++;
	const bool was_active = active();
	if (reply.finished && was_active && !from_start) {
		// The sign-in this card started has finished: the service stored the key
		view_.phase = SigninPhase::Success;
		view_.message.clear();
		success_ = true;
		return;
	}
	if (reply.phase == "waiting") {
		view_.phase = SigninPhase::Waiting;
		view_.user_code = reply.user_code;
		view_.address = reply.address;
		until_poll_ = kPollSeconds;
	} else if (reply.phase == "starting") {
		view_.phase = SigninPhase::Starting;
		until_poll_ = kStartingPollSeconds;
	} else if (reply.phase == "failed") {
		fail(reply.message.empty() ? "The sign-in did not finish. Try again." : reply.message);
	} else if (was_active && !from_start && !reply.message.empty()) {
		fail(reply.message);   // it was approved, but the key could not be stored
	} else if (was_active && !from_start) {
		// idle: the service stopped it (cancelled elsewhere, or it timed out) 
		view_ = SigninView();
	}
}

void SigninFlow::fail(const std::string &why) {
	view_.phase = SigninPhase::Failed;
	view_.message = why;
	view_.user_code.clear();
	polling_ = false;
}

} // namespace dm
