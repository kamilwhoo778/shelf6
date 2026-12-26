// Signing in to a provider with a device code, from the title's side (web: renderSignin, pollSignin, the
// signin-start / signin-cancel / logout buttons).
//
// The service does the work: POST signin starts it, GET signin?provider= tells how it goes. The title only shows what it
// is told: the user code and the address to enter it on. The device code stays with the service and is never here. This
// class asks, polls every two seconds while a code is waiting, and says when the account is in. Nothing here is logged.
#pragma once

#include "results.hpp"

#include <string>

namespace dm {

enum class SigninPhase {
	Idle,      // nothing running
	Starting,  // the service is asking the provider for a code
	Waiting,   // the code is on screen: waiting for the user to approve it
	Success,   // the account is signed in (this sign-in finished)
	Failed,    // the provider or the service said no
};

// What GET signin answers (src/signin.c: signin_json)
struct SigninReply {
	bool ok = false;
	std::string phase;       // idle, starting, waiting, failed
	std::string user_code;
	std::string address;     // verification_url
	std::string message;
	bool available = true;
	bool logged_in = false;  // a key is stored: when signing in again that is the old one
	bool finished = false;   // this sign-in stored its key (a service that does not say: logged_in)
};
SigninReply parse_signin(const json::Value &doc);

struct SigninView {
	SigninPhase phase = SigninPhase::Idle;
	std::string user_code;   // shown only
	std::string address;
	std::string message;     // why it failed, in plain language
	int polls = 0;           // how many answers this sign-in has had (the tests count them)
};

class SigninFlow {
public:
	static constexpr double kPollSeconds = 2.0;       // while a code waits (web: setTimeout 2000)
	static constexpr double kStartingPollSeconds = 0.75; // while the service still fetches the code

	SigninFlow(ResultRouter &router, std::string provider_id) : router_(router), provider_(std::move(provider_id)) {}

	const std::string &provider() const { return provider_; }
	const SigninView &view() const { return view_; }
	bool active() const { return view_.phase == SigninPhase::Starting || view_.phase == SigninPhase::Waiting; }

	// POST signin. Starting at once; the first answer brings the code.
	void start();
	// POST signin/cancel; the card goes at once, as the web page's does
	void cancel();
	// Once a frame
	void update(double dt);
	// A sign-in that finished since the last call: true once
	bool take_success();
	// Forget a finished or failed sign-in (the card closes)
	void reset();
	// A sign-in that the service already runs (the title was closed and opened again): look at it once
	void look();

private:
	void poll();
	void apply(const SigninReply &reply, bool from_start);
	void fail(const std::string &why);

	ResultRouter &router_;
	std::string provider_;
	SigninView view_;
	uint64_t epoch_ = 0;     // grows with each start, cancel and reset: an answer of an older one is dropped
	double until_poll_ = 0.0;
	bool polling_ = false;   // a poll is in flight
	bool success_ = false;
	int misses_ = 0;         // answers that did not come, in a row
};

} // namespace dm
