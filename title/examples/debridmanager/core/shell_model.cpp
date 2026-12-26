#include "shell_model.hpp"

#include "space_offer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dm {

// ---------- sections ----------

const char *section_label(SectionId id) {
	switch (id) {
	case SectionId::TorBox: return "TorBox";
	case SectionId::RealDebrid: return "Real-Debrid";
	case SectionId::Premiumize: return "Premiumize";
	case SectionId::AllDebrid: return "AllDebrid";
	case SectionId::Downloads: return "Downloads";
	case SectionId::Install: return "Install";
	case SectionId::Settings: return "Settings";
	}
	return "";
}

const char *provider_id(SectionId id) {
	switch (id) {
	case SectionId::TorBox: return "torbox";
	case SectionId::RealDebrid: return "realdebrid";
	case SectionId::Premiumize: return "premiumize";
	case SectionId::AllDebrid: return "alldebrid";
	default: return nullptr;
	}
}

SectionId step_section(SectionId current, int delta) {
	int n = std::clamp(static_cast<int>(current) + delta, 0, kSectionCount - 1);
	return static_cast<SectionId>(n);
}

// ---------- tabs ----------

int tab_after(const Tabs &tabs, int delta, bool dialog_open) {
	if (dialog_open || tabs.count < 2 || delta == 0)
		return -1;
	int n = (tabs.index + (delta > 0 ? 1 : -1)) % tabs.count;
	if (n < 0)
		n += tabs.count;
	return n;
}

const char *tab_hint(const Tabs &tabs, bool dialog_open) { return dialog_open || tabs.count < 2 ? nullptr : tabs.hint; }

// ---------- back ----------

BackAction next_back(const BackState &state) {
	if (state.menu_open)
		return BackAction::CloseMenu;
	if (state.dialog_open)
		return BackAction::CloseDialog;
	if (state.zone == Zone::Content)
		return state.section_depth > 0 ? BackAction::SectionBack : BackAction::FocusRail;
	return BackAction::None;
}

// ---------- text ----------

namespace {

// One decimal below 100, none from 100 up, so a column of sizes stays about the same width
std::string scaled(double value, const char *unit) {
	char buf[48];
	if (value >= 100.0)
		std::snprintf(buf, sizeof buf, "%.0f %s", value, unit);
	else
		std::snprintf(buf, sizeof buf, "%.1f %s", value, unit);
	return buf;
}

} // namespace

std::string format_bytes(int64_t bytes) {
	if (bytes < 0)
		bytes = 0;
	const double b = static_cast<double>(bytes);
	if (bytes < 1024)
		return std::to_string(bytes) + " B";
	if (b < 1024.0 * 1024.0)
		return scaled(b / 1024.0, "KB");
	if (b < 1024.0 * 1024.0 * 1024.0)
		return scaled(b / (1024.0 * 1024.0), "MB");
	if (b < 1024.0 * 1024.0 * 1024.0 * 1024.0)
		return scaled(b / (1024.0 * 1024.0 * 1024.0), "GB");
	return scaled(b / (1024.0 * 1024.0 * 1024.0 * 1024.0), "TB");
}

std::string format_speed(int64_t bytes_per_second) {
	return format_bytes(bytes_per_second) + "/s";
}

std::string format_free(int64_t free_bytes) {
	if (free_bytes < 0)
		return std::string();
	return format_bytes(free_bytes) + " free";
}

std::string format_eta(int64_t seconds) {
	if (seconds <= 0)
		return std::string();
	if (seconds >= 100 * 3600)
		return std::string();
	const int64_t h = seconds / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
	char buf[32];
	if (h > 0)
		std::snprintf(buf, sizeof buf, "%lldh %lldm", static_cast<long long>(h), static_cast<long long>(m));
	else if (m > 0)
		std::snprintf(buf, sizeof buf, "%lldm %llds", static_cast<long long>(m), static_cast<long long>(s));
	else
		std::snprintf(buf, sizeof buf, "%llds", static_cast<long long>(s));
	return buf;
}

std::string install_activity_text(const InstallActivity &a) {
	std::string out;
	if (a.running > 0)
		out = "Installing " + std::to_string(a.running);
	if (a.waiting > 0)
		out += std::string(out.empty() ? "" : "  \xC2\xB7  ") + std::to_string(a.waiting) + " waiting";
	return out;
}

StripText strip_text(const Snapshot &snapshot, const InstallActivity &installs) {
	StripText t;
	switch (snapshot.daemon.state) {
	case DaemonState::Connected:
		t.service = "Connected";
		t.service_tone = Tone::Good;
		break;
	case DaemonState::Probing:
		t.service = "Looking for the service";
		t.service_tone = Tone::Busy;
		break;
	case DaemonState::Starting:
	case DaemonState::Waiting:
		t.service = "Starting the service";
		t.service_tone = Tone::Busy;
		break;
	case DaemonState::Replacing:
		t.service = "Updating the service";
		t.service_tone = Tone::Busy;
		break;
	case DaemonState::Failed:
		t.service = "Not running";
		t.service_tone = Tone::Bad;
		break;
	}
	if (snapshot.connected()) {
		if (snapshot.space.has()) {
			const StripSpace room = strip_space(snapshot.space.value);
			t.space = room.text;
			t.space_compact = room.compact;
		}
		if (snapshot.summary.active > 0) {
			t.transfers = std::to_string(snapshot.summary.active) + " active";
			t.transfers_active = true;
			if (snapshot.summary.speed > 0)
				t.transfers += ", " + format_speed(snapshot.summary.speed);
		} else if (snapshot.summary.queued > 0) {
			t.transfers = std::to_string(snapshot.summary.queued) + " queued";  // debrid-manager: Task 7
		} else if (!installs.any()) {
			t.transfers = "No active transfers";
		}
		// installs the console is running are transfers too: after the downloads' words when both are going
		if (installs.any()) {
			t.transfers += std::string(t.transfers.empty() ? "" : "  \xC2\xB7  ") + install_activity_text(installs);
			t.transfers_active = true;
		}
	}
	t.warning = snapshot.daemon.warning;
	return t;
}

StartupText startup_text(const DaemonStatus &status) {
	StartupText t;
	switch (status.state) {
	case DaemonState::Probing:
		t.headline = "Looking for the Debrid Manager service";
		t.detail = "This takes a moment.";
		break;
	case DaemonState::Starting:
		t.headline = "Starting the Debrid Manager service";
		t.detail = "It keeps your downloads going in the background.";
		break;
	case DaemonState::Waiting:
		t.headline = "Starting the Debrid Manager service";
		t.detail = "Waiting for it to answer.";
		break;
	case DaemonState::Replacing:
		t.headline = "Updating the Debrid Manager service";
		t.detail = "A newer version is replacing the one that was running.";
		break;
	case DaemonState::Connected:
		t.headline = "Connected";
		t.done = true;
		break;
	case DaemonState::Failed:
		t.detail = status.reason.empty() ? std::string("The service did not answer.") : status.reason;
		t.failed = true;
		if (status.no_loader)
			t.calm = true;   // the sentence is the whole message
		else
			t.headline = "Debrid Manager could not start";
		break;
	}
	return t;
}

std::vector<StartupButton> startup_buttons(const DaemonStatus &status) {
	if (status.state != DaemonState::Failed)
		return {};
	if (status.no_loader)
		return {{StartupAction::GettingStarted, StartupPad::Cross, "Getting started"}, {StartupAction::TryAgain, StartupPad::Square, "Try again"}};
	return {{StartupAction::TryAgain, StartupPad::Cross, "Try again"}};
}

const char *getting_started_title() { return "Getting started"; }

std::vector<std::string> getting_started_lines() {
	return {
	    "Debrid Manager runs its downloads in a small background service, and the console needs a payload loader to start it. Most "
	    "jailbreak setups include one.",
	    "",
	    "1. Run your jailbreak, so kstuff or etaHEN is active.",
	    "2. Make sure an ELF loader is running on port 9021, such as elfldr, or etaHEN with its ELF loader turned on.",
	    "",
	    "> Or add Debrid Manager to Payload Manager and let it load the service at start. Its source is "
	    "gitlab.com/johninnld/debrid-manager-ps5/-/raw/main/payloads.json",
	};
}

StartupScreen::Event StartupScreen::update(const DaemonStatus &status, bool cross, bool square, bool circle) {
	const bool help = status.state == DaemonState::Failed && status.no_loader;
	if (guide_open_) {
		if (!help) {
			guide_open_ = false;
			return Event::GuideEnded;
		}
		if (circle) {
			guide_open_ = false;
			return Event::CloseGuide;
		}
		return Event::None;   // the page takes the pad: Cross and Square do nothing behind it
	}
	for (const StartupButton &button : startup_buttons(status)) {
		if (!(button.pad == StartupPad::Cross ? cross : square))
			continue;
		if (button.action == StartupAction::TryAgain)
			return Event::Retry;
		if (button.action == StartupAction::GettingStarted) {
			guide_open_ = true;
			return Event::OpenGuide;
		}
	}
	return Event::None;
}

// ---------- downloads ----------

namespace {
void add_progress(Progress &p, double &done, double &total, double of, double size) {
	p.active++;
	if (size > 0.0) {
		total += size;
		done += std::clamp(of, 0.0, size);
	}
}
void finish_progress(Progress &p, double done, double total) {
	if (total <= 0.0)
		return;
	p.known = true;
	p.fraction = std::clamp(done / total, 0.0, 1.0);
}
} // namespace

Progress downloads_progress(const Snapshot &snapshot) {
	Progress p;
	double done = 0.0, total = 0.0;
	for (const json::Value &job : snapshot.jobs.value["jobs"].items())
		if (job_is_active(job.str("state")))  // debrid-manager: Task 7, queued is not active
			add_progress(p, done, total, job.number("done"), job.number("total"));
	finish_progress(p, done, total);
	return p;
}

Progress installs_progress(const Snapshot &snapshot, const InstallActivity &installs) {
	Progress p;
	double done = 0.0, total = 0.0;
	for (const json::Value &stream : snapshot.streams.value["streams"].items())
		if (!stream_is_local(stream) && install_is_active(stream.str("install")))
			add_progress(p, done, total, stream.number("served"), stream.number("size"));
	p.active += installs.running;
	finish_progress(p, done, total);
	return p;
}

// ---------- providers ----------

bool provider_signed_in(const Snapshot &snapshot, SectionId id) {
	const char *key = provider_id(id);
	if (!key)
		return false;
	return snapshot.status.value["providers"][key].flag("logged_in");
}

bool provider_refused(const Snapshot &snapshot, SectionId id) {
	return provider_signed_in(snapshot, id) && snapshot.status.value["providers"][provider_id(id)].flag("refused");
}

bool any_provider_signed_in(const Snapshot &snapshot) {
	for (int i = 0; i < kSectionCount; i++)
		if (provider_signed_in(snapshot, static_cast<SectionId>(i)))
			return true;
	return false;
}

// ---------- toasts ----------

uint64_t ToastQueue::push(std::string text, ToastKind kind, float lifetime) {
	Toast t;
	t.id = next_id_++;
	t.text = std::move(text);
	t.kind = kind;
	t.lifetime = lifetime;
	items_.push_back(std::move(t));
	while (static_cast<int>(items_.size()) > kMax)
		items_.erase(items_.begin());
	return items_.back().id;
}

void ToastQueue::update(float dt) {
	for (Toast &t : items_)
		t.age += dt;
	items_.erase(std::remove_if(items_.begin(), items_.end(), [](const Toast &t) { return t.age >= t.lifetime; }), items_.end());
}

void ToastQueue::dismiss_all() { items_.clear(); }

float ToastQueue::presence(const Toast &toast) {
	const float in = std::clamp(toast.age / kSlideIn, 0.0f, 1.0f);
	const float out = std::clamp((toast.lifetime - toast.age) / kSlideOut, 0.0f, 1.0f);
	return std::min(in, out);
}

// ---------- smoothing ----------

float ease_toward(float value, float target, float dt, float tau) {
	if (dt <= 0.0f)
		return value;
	if (tau <= 0.0f)
		return target;
	return target + (value - target) * std::exp(-dt / tau);
}

} // namespace dm
