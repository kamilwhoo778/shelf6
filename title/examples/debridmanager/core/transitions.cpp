#include "transitions.hpp"

namespace dm {

Outcome outcome_of(const dl::Item &item) {
	if (item.install) {
		if (item.raw == "installed")
			return Outcome::Installed;
		if (item.raw == "failed")
			return Outcome::InstallFailed;
		if (item.raw == "needs_answer")
			return Outcome::NeedsAnswer;
		if (item.raw == "unconfirmed")
			return Outcome::Unconfirmed;
		return Outcome::None;
	}
	if (item.raw == "done")
		return item.complete ? Outcome::Finished : Outcome::None;   // "Waiting": more parts are still to come
	if (item.raw == "failed") {
		if (item.needpass)
			return Outcome::NeedsPassword;
		if (item.nospace)
			return Outcome::NeedsStorage;
		return Outcome::Failed;
	}
	return Outcome::None;
}

std::string short_name(const std::string &name, size_t max) {
	// count characters, not bytes (UTF-8)
	size_t chars = 0, cut = name.size();
	for (size_t i = 0; i < name.size(); i++) {
		if ((static_cast<unsigned char>(name[i]) & 0xC0) == 0x80)
			continue;
		if (chars == max - 3)
			cut = i;
		chars++;
	}
	if (chars <= max)
		return name;
	return name.substr(0, cut) + "...";
}

namespace {
Event make_event(Outcome outcome, const dl::Item &item) {
	Event e;
	e.outcome = outcome;
	e.key = item.key;
	e.name = item.name;
	const std::string name = short_name(item.name.empty() ? std::string("A download") : item.name);
	switch (outcome) {
	case Outcome::Finished:
		e.text = name + (item.image_install ? " registered with ShadowMountPlus." : " finished downloading.");
		e.kind = ToastKind::Success;
		break;
	case Outcome::Failed:
		e.text = name + " failed" + (item.note.empty() ? std::string(".") : ": " + item.note);
		e.kind = ToastKind::Error;
		e.lifetime = 8.0f;
		break;
	case Outcome::NeedsPassword:
		e.text = name + " needs a password. Open Downloads to enter it.";
		e.kind = ToastKind::Warning;
		e.lifetime = 8.0f;
		break;
	case Outcome::NeedsStorage:
		e.text = name + " needs more free space.";
		e.kind = ToastKind::Warning;
		e.lifetime = 8.0f;
		break;
	case Outcome::Installed:
		e.text = name + " is installed.";
		e.kind = ToastKind::Success;
		e.lifetime = 7.0f;
		break;
	case Outcome::InstallFailed:
		e.text = "Installing " + name + " failed" + (item.note.empty() ? std::string(".") : ": " + item.note);
		e.kind = ToastKind::Error;
		e.lifetime = 8.0f;
		break;
	case Outcome::NeedsAnswer:
		e.text = name + " needs your answer. Open Downloads to give it.";
		e.kind = ToastKind::Warning;
		e.lifetime = 8.0f;
		break;
	case Outcome::Unconfirmed:
		e.text = "The PS5 has not confirmed that " + name + " is installed.";
		e.kind = ToastKind::Warning;
		e.lifetime = 8.0f;
		break;
	case Outcome::None: break;
	}
	return e;
}
} // namespace

std::vector<Event> TransitionWatcher::observe(const std::vector<dl::Item> &items) {
	std::vector<Event> events;
	std::map<std::string, Outcome> now;
	for (const dl::Item &item : items) {
		const Outcome outcome = outcome_of(item);
		now[item.key] = outcome;
		if (!primed_)
			continue;
		auto before = last_.find(item.key);
		const Outcome was = before == last_.end() ? Outcome::None : before->second;
		if (outcome != Outcome::None && outcome != was)
			events.push_back(make_event(outcome, item));
	}
	last_ = std::move(now);
	primed_ = true;
	return events;
}

} // namespace dm
