// Toasts for the moments a transfer changes state: finished, failed, needs a password, needs room, a package
// delivered, an install failed. GPU-free and host-tested. One event per transition, never on the first answer
// after the title starts (a job that was already finished when it opened does not announce itself).
#pragma once

#include "downloads.hpp"
#include "shell_model.hpp"

#include <map>
#include <string>
#include <vector>

namespace dm {

enum class Outcome { None, Finished, Failed, NeedsPassword, NeedsStorage, Installed, InstallFailed, NeedsAnswer, Unconfirmed };

// How an item stands, as far as announcing goes: None for anything still going or put aside by the user
Outcome outcome_of(const dl::Item &item);

struct Event {
	Outcome outcome = Outcome::None;
	std::string key;
	std::string name;
	std::string text;   // the toast's words
	ToastKind kind = ToastKind::Info;
	float lifetime = 5.0f;
};

class TransitionWatcher {
public:
	// The whole list after an answer. The first call only learns what is there. After that, an item whose outcome
	// changed to something other than None (or that is new and already has one) gives one event; an item that
	// returns to None (a retry) can announce its next outcome again.
	std::vector<Event> observe(const std::vector<dl::Item> &items);
	bool primed() const { return primed_; }

private:
	bool primed_ = false;
	std::map<std::string, Outcome> last_;
};

// A name cut to fit a toast, with "..." when it was longer than `max` characters
std::string short_name(const std::string &name, size_t max = 44);

} // namespace dm
