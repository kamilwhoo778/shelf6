#include "title_update.hpp"

#include "client.hpp"
#include "shell_model.hpp"

#include <algorithm>

namespace dm {

namespace {

constexpr double kPollSeconds = 1.0;
constexpr int kMissesBeforeGivingUp = 10;

std::string with_text(const std::string &a, const std::string &b) { return b.empty() ? a : a + " " + b; }

float fraction(int64_t done, int64_t total) {
	if (total <= 0)
		return -1.0f;
	return std::clamp(static_cast<float>(static_cast<double>(done) / static_cast<double>(total)), 0.0f, 1.0f);
}

} // namespace

std::string format_progress(int64_t done, int64_t total) {
	if (total <= 0)
		return std::string();
	return format_bytes(std::min(done, total)) + " of " + format_bytes(total);
}

TitleUpdateInfo parse_title_update(const json::Value &doc) {
	TitleUpdateInfo u;
	if (!doc.is_object())
		return u;
	u.ok = true;
	u.installed = doc.str("installed");
	u.latest = doc.str("latest");
	u.tag = doc.str("tag");
	u.newer = doc.flag("newer");
	u.asset = doc.flag("asset");
	u.checksum = doc.flag("checksum");
	u.available = doc.flag("available");
	u.size = doc.integer("size", 0);
	u.check_error = doc.str("check_error");
	u.running = doc.flag("running");
	u.phase = doc.str("phase", "idle");
	u.done = doc.integer("done", 0);
	u.total = doc.integer("total", 0);
	u.error = doc.str("error");
	u.warning = doc.str("warning");
	u.version = doc.str("version");
	return u;
}

void ServiceTitleUpdater::fail(const std::string &text) {
	state_.phase = TitleUpdatePhase::Failed;
	last_error_ = text;
	describe();
	announcement_ = state_.text;
}

// Turns the phase and what the service said into the card's words
void ServiceTitleUpdater::describe() {
	TitleUpdateState &s = state_;
	const std::string installed = info_.installed.empty() ? title_version_ : info_.installed;
	s.installed = installed;
	s.latest = info_.latest;
	s.tone = UpdateTone::Normal;
	s.pill_enabled = false;
	s.installable = false;
	s.progress = -1.0f;
	s.done = info_.done;
	s.total = info_.total;
	const std::string next = info_.latest.empty() ? std::string("the new version") : "Debrid Manager " + info_.latest;
	const std::string sized = format_progress(info_.done, info_.total);
	switch (s.phase) {
	case TitleUpdatePhase::Unavailable:
		s.headline = "Debrid Manager title";
		s.text = "Updating the title from here is not available.";
		s.pill = "Not available";
		break;
	case TitleUpdatePhase::Idle:
		s.headline = "Debrid Manager title";
		s.text = "Version " + installed + ". Check whether a newer one is out.";
		s.pill = "Check now";
		s.pill_enabled = true;
		break;
	case TitleUpdatePhase::Checking:
		s.headline = "Debrid Manager title";
		s.text = "Version " + installed + ". Checking for updates...";
		s.pill = "Checking...";
		break;
	case TitleUpdatePhase::UpToDate:
		s.headline = "Debrid Manager is up to date";
		s.text = "Version " + installed + " is the latest.";
		s.pill = "Check now";
		s.pill_enabled = true;
		s.tone = UpdateTone::Good;
		break;
	case TitleUpdatePhase::Available:
		s.headline = "Debrid Manager " + info_.latest + " is available";
		s.text = "You have " + installed + ". It downloads while you keep using the title, then the title closes once to finish and opens again by itself.";
		s.pill = "Update now";
		s.pill_enabled = true;
		s.installable = true;
		break;
	case TitleUpdatePhase::Blocked:
		s.headline = "Debrid Manager " + info_.latest + " is out";
		s.text = !info_.asset ? "It cannot be installed from here yet: this release has no title package."
		                      : "It cannot be installed from here: this release has no checksum to verify the download with.";
		s.pill = "Check now";
		s.pill_enabled = true;
		s.tone = UpdateTone::Warning;
		break;
	case TitleUpdatePhase::Downloading:
		s.headline = "Updating to " + next;
		s.text = with_text("Downloading the update.", sized);
		s.pill = "Updating...";
		s.progress = fraction(info_.done, info_.total);
		break;
	case TitleUpdatePhase::Verifying:
		s.headline = "Updating to " + next;
		s.text = "Checking the download is complete and safe to install...";
		s.pill = "Updating...";
		break;
	case TitleUpdatePhase::Unpacking:
		s.headline = "Updating to " + next;
		s.text = with_text("Preparing the new version.", sized);
		s.pill = "Updating...";
		s.progress = fraction(info_.done, info_.total);
		break;
	case TitleUpdatePhase::WaitingForClose:
		s.headline = "Close Debrid Manager to finish the update";
		s.text = "The new version is ready. It installs a few seconds after the title closes, then opens again by itself.";
		s.pill = "Close";
		s.pill_enabled = true;
		s.tone = UpdateTone::Warning;
		break;
	case TitleUpdatePhase::Installing:
		s.headline = "Installing " + next;
		s.text = "Putting the new version in place...";
		s.pill = "Installing...";
		break;
	case TitleUpdatePhase::Finishing:
		s.headline = "Installing " + next;
		s.text = "Almost done. The new version opens in a moment...";
		s.pill = "Installing...";
		break;
	case TitleUpdatePhase::Done:
		s.headline = next + " is installed";
		s.text = info_.warning.empty() ? "It opens by itself. If it does not, open Debrid Manager from the home screen." : info_.warning;
		s.pill = "Check now";
		s.pill_enabled = true;
		s.tone = UpdateTone::Good;
		break;
	case TitleUpdatePhase::Failed:
		s.headline = started_here_ ? "The title update did not finish" : "Could not check for updates";
		s.text = last_error_.empty() ? std::string("Something went wrong.") : last_error_;
		s.tone = UpdateTone::Bad;
		s.pill_enabled = true;
		s.installable = info_.available;
		s.pill = info_.available ? "Try again" : "Check now";
		break;
	}
}

void ServiceTitleUpdater::adopt(const TitleUpdateInfo &info) {
	const TitleUpdatePhase before = state_.phase;
	info_ = info;
	misses_ = 0;
	TitleUpdatePhase phase = TitleUpdatePhase::UpToDate;
	const std::string &p = info.phase;
	if (info.running) {
		started_here_ = true;
		if (p == "downloading") phase = TitleUpdatePhase::Downloading;
		else if (p == "verifying") phase = TitleUpdatePhase::Verifying;
		else if (p == "staging") phase = TitleUpdatePhase::Unpacking;
		else if (p == "waiting_for_title_exit") phase = TitleUpdatePhase::WaitingForClose;
		else if (p == "installing") phase = TitleUpdatePhase::Installing;
		else phase = TitleUpdatePhase::Finishing;
	} else if (started_here_ && p == "failed") {
		phase = TitleUpdatePhase::Failed;
		last_error_ = info.error.empty() ? std::string("Something went wrong.") : info.error;
	} else if (started_here_ && p == "done") {
		phase = TitleUpdatePhase::Done;
	} else if (info.latest.empty() && !info.check_error.empty()) {
		phase = TitleUpdatePhase::Failed;
		last_error_ = "Could not check: " + info.check_error;
	} else if (info.available) {
		phase = TitleUpdatePhase::Available;
	} else if (info.newer) {
		phase = TitleUpdatePhase::Blocked;
	}
	state_.phase = phase;
	describe();
	if (phase != before) {
		if (phase == TitleUpdatePhase::WaitingForClose)
			announcement_ = "The update is ready. Close Debrid Manager to finish it.";
		else if (phase == TitleUpdatePhase::Failed && started_here_)
			announcement_ = state_.text;
	}
}

void ServiceTitleUpdater::check(CheckKind kind) {
	if (state_.busy())
		return;
	const uint64_t epoch = ++epoch_;
	const bool announce = kind == CheckKind::Asked;
	state_.phase = TitleUpdatePhase::Checking;
	describe();
	router_.submit(api::title_update_check(), [this, epoch, announce](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		if (!r.reply.ok) {
			state_.phase = TitleUpdatePhase::Failed;
			last_error_ = "Could not check: " + (r.reply.unreachable ? std::string("the service did not answer") : r.reply.error);
			info_.available = false;
			describe();
			if (announce)
				announcement_ = last_error_;
			return;
		}
		const TitleUpdateInfo info = parse_title_update(r.reply.json);
		adopt(info);
		if (announce && state_.phase == TitleUpdatePhase::Available)
			announcement_ = "Update available: Debrid Manager " + info.latest;
		else if (announce && state_.phase == TitleUpdatePhase::UpToDate)
			announcement_ = "Debrid Manager is up to date (" + state_.installed + ")";
		else if (announce && state_.phase == TitleUpdatePhase::Failed)
			announcement_ = state_.text;
	});
}

void ServiceTitleUpdater::install() {
	if (!state_.can_install())
		return;
	const uint64_t epoch = ++epoch_;
	started_here_ = true;
	info_.running = true;
	info_.phase = "downloading";
	info_.done = info_.total = 0;
	state_.phase = TitleUpdatePhase::Downloading;
	since_poll_ = 0.0;
	describe();
	router_.submit(api::title_update_start(), [this, epoch](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		if (!r.reply.ok) {
			// a refusal (already up to date, no checksum, an update already running) or no answer at all
			info_.running = false;
			info_.available = r.reply.unreachable;   // an unreachable service: trying again is fine
			fail(r.reply.unreachable ? std::string("The service did not answer, so the update did not start.") : r.reply.error);
			return;
		}
		adopt(parse_title_update(r.reply.json));
	});
}

void ServiceTitleUpdater::poll() {
	if (polling_)
		return;
	polling_ = true;
	const uint64_t epoch = epoch_;
	router_.submit(api::title_update_progress(), [this, epoch](const ActionResult &r) {
		polling_ = false;
		if (epoch != epoch_)
			return;
		if (!r.reply.ok) {
			if (++misses_ >= kMissesBeforeGivingUp) {
				info_.running = false;
				info_.available = true;
				fail("The service stopped answering. Check for updates and try again.");
			}
			return;
		}
		adopt(parse_title_update(r.reply.json));
	});
}

void ServiceTitleUpdater::update(double dt) {
	const bool progressing = state_.busy() && state_.phase != TitleUpdatePhase::Checking;
	if (!progressing)
		return;
	since_poll_ += dt;
	if (since_poll_ >= kPollSeconds && !polling_) {
		since_poll_ = 0.0;
		poll();
	}
}

std::string ServiceTitleUpdater::take_announcement() {
	std::string s;
	s.swap(announcement_);
	return s;
}

} // namespace dm
