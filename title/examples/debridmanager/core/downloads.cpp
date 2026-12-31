#include "downloads.hpp"

#include <algorithm>
#include <cmath>

namespace dm::dl {

namespace {

bool one_of(const std::string &s, std::initializer_list<const char *> words) {
	for (const char *w : words)
		if (s == w)
			return true;
	return false;
}

// "A · B", leaving out the empty parts
std::string joined(const std::vector<std::string> &parts) {
	std::string out;
	for (const std::string &p : parts) {
		if (p.empty())
			continue;
		if (!out.empty())
			out += " \xC2\xB7 ";
		out += p;
	}
	return out;
}

std::string source_of(const std::string &kind) {
	if (kind == "rd")
		return "Real-Debrid";
	if (kind.compare(0, 2, "pm") == 0)
		return "Premiumize";
	if (kind == "ad")
		return "AllDebrid";
	if (kind == "url")
		return "Direct link";
	return "TorBox";
}

// "2m 10s left" for what remains at this speed, empty when it cannot be said
int64_t eta_of(int64_t total, int64_t done, int64_t speed, bool running) {
	if (!running || speed <= 0 || total <= done)
		return -1;
	return (total - done + speed - 1) / speed;
}

std::string left_text(int64_t eta) {
	const std::string t = eta >= 0 ? format_eta(eta) : std::string();
	return t.empty() ? t : t + " left";
}

} // namespace

Item job_item(const json::Value &j) {
	Item it;
	it.id = static_cast<int>(j.integer("id"));
	it.key = "job:" + std::to_string(it.id);
	it.name = j.str("name");
	it.raw = j.str("state");
	it.source = source_of(j.str("kind"));
	it.needpass = j.flag("needpass");
	it.nospace = j.flag("nospace");
	it.waiting_parts = j.flag("waiting_parts");
	it.complete = j.flag("complete");
	it.image_install = j.flag("image_install");
	it.image_saved = j.flag("image_saved");
	it.path = j.str("path");
	it.folder = j.str("folder");
	it.need = j.integer("need");
	it.largest = j.integer("largest");
	const std::string &s = it.raw;
	it.post = s == "unpacking" || s == "moving";
	it.busy = one_of(s, {"queued", "starting", "downloading", "unpacking", "moving"});
	it.running = s == "downloading";
	it.active = job_is_active(s);
	it.failed = it.attention = s == "failed";
	it.total = static_cast<int64_t>(j.number(it.post ? "x_total" : "total"));
	it.done = static_cast<int64_t>(j.number(it.post ? "x_done" : "done"));
	it.speed = static_cast<int64_t>(j.number("speed"));
	it.percent = it.total > 0 ? std::min(100.0, static_cast<double>(it.done) / static_cast<double>(it.total) * 100.0) : 0.0;

	// the words (web jobModel): the three flags speak before the state does
	if (it.waiting_parts)
		it.label = "Waiting for archive parts";
	else if (it.needpass)
		it.label = "Needs password";
	else if (it.nospace)
		it.label = "Needs storage";
	else if (s == "done")
		it.label = it.complete ? (it.image_install ? "Registered" : "Complete") : "Waiting";
	else if (s == "downloading")
		it.label = it.image_saved ? "Registering" : it.image_install ? "Installing image" : "Downloading";
	else if (s == "unpacking")
		it.label = "Unpacking";
	else if (s == "moving")
		it.label = "Moving";
	else if (s == "queued")
		it.label = "Queued";
	else if (s == "paused")
		it.label = "Paused";
	else if (s == "failed")
		it.label = "Failed";
	else if (s == "cancelled")
		it.label = "Cancelled";
	else if (s == "starting")
		it.label = "Starting";
	else
		it.label = s;
	it.tone = it.complete ? Tone::Good : (it.failed || it.needpass || it.nospace) ? Tone::Bad : Tone::Busy;
	it.indeterminate = it.post && it.total <= 0;

	if (s == "queued")
		it.phase = Phase::Queued;
	else if (s == "starting")
		it.phase = Phase::Starting;
	else if (s == "downloading")
		it.phase = Phase::Running;
	else if (s == "unpacking")
		it.phase = Phase::Unpacking;
	else if (s == "moving")
		it.phase = Phase::Moving;
	else if (s == "done")
		it.phase = Phase::Done;
	else if (s == "paused")
		it.phase = Phase::Paused;
	else if (s == "failed")
		it.phase = Phase::Failed;
	else
		it.phase = Phase::Cancelled;

	// which treatment the bar gets
	if (it.needpass || it.nospace || it.failed)
		it.look = Look::Failed;
	else if (it.waiting_parts)
		it.look = Look::Waiting;
	else if (s == "downloading")
		it.look = Look::Active;
	else if (it.post)
		it.look = it.indeterminate ? Look::Indeterminate : Look::Active;
	else if (s == "done")
		it.look = it.complete ? Look::Done : Look::Waiting;
	else if (s == "paused" || s == "cancelled")
		it.look = Look::Paused;
	else
		it.look = Look::Waiting;

	it.eta = eta_of(it.total, it.done, it.speed, it.running);
	it.metrics = (it.total > 0 ? format_bytes(it.done) + " / " + format_bytes(it.total)
	              : it.done > 0 ? format_bytes(it.done)
	              : it.post     ? std::string("Starting...")
	                            : std::string("Size unavailable")) +
	             (it.post && it.total > 0 ? " \xC2\xB7 " + std::to_string(static_cast<int>(std::floor(it.percent))) + "%" : std::string());
	if (it.running && it.speed > 0)
		it.pace = format_speed(it.speed) + (it.eta >= 0 ? " \xC2\xB7 " + left_text(it.eta) : std::string());
	const std::string err = j.str("err"), note = j.str("note");
	it.note = !err.empty() ? err : note;

	const int win = static_cast<int>(j.integer("win")), conns = static_cast<int>(j.integer("conns"));
	const int slots = win > 0 ? win : conns > 0 ? conns : 1;
	it.details = joined({std::to_string(j.integer("active")) + " of " + std::to_string(slots) + (slots == 1 ? " connection" : " connections") + " active",
	                     j.str("cdn"), j.str("http_ver").empty() ? std::string() : "HTTP/" + j.str("http_ver"),
	                     j.flag("usb_mode") ? std::string("USB sequential writes") : std::string()});
	return it;
}

Item install_item(const json::Value &j) {
	Item it;
	it.install = true;
	it.sid = j.str("id");
	it.key = "install:" + it.sid;
	it.name = j.str("name");
	it.local = stream_is_local(j);
	it.title = j.str("title");
	if (it.title.empty())
		it.title = it.name.size() > 4 && it.name.compare(it.name.size() - 4, 4, ".pkg") == 0 ? it.name.substr(0, it.name.size() - 4) : it.name;
	it.raw = j.str("install");
	it.source = "Stream Install";
	const std::string &s = it.raw;
	it.busy = install_is_active(s);
	it.active = it.busy;
	it.running = s == "installing";
	it.failed = s == "failed";
	it.total = static_cast<int64_t>(j.number("size"));
	it.done = static_cast<int64_t>(j.number("served"));
	const std::string kind = j.str("package_kind");
	it.what = kind == "base" ? "Base game" : kind == "patch" ? "Patch" : kind == "dlc" ? "DLC" : "Package";
	if (it.total > 0)
		it.what += "  \xC2\xB7  " + format_bytes(it.total);
	it.speed = j.flag("speed_ok") ? static_cast<int64_t>(j.number("speed")) : 0;
	it.percent = it.total > 0 ? std::min(100.0, static_cast<double>(it.done) / static_cast<double>(it.total) * 100.0) : 0.0;
	for (const json::Value &q : j["questions"].items())
		it.questions.push_back(q.str("text"));
	// Every state the service has (src/instqueue.c). "installed" is the only good one: the console's own records say so.
	struct State {
		const char *raw, *label;
		Phase phase;
		Look look;
		Tone tone;
		bool attention;
		const char *note;
	};
	static const State kStates[] = {
	    {"waiting", "Waiting", Phase::Queued, Look::Waiting, Tone::Busy, false, "It installs when the ones before it are done."},
	    {"starting", "Starting", Phase::Starting, Look::Waiting, Tone::Busy, false, "The PS5 asks for the package in a moment."},
	    {"installing", "Installing", Phase::Running, Look::Active, Tone::Busy, false, "The PS5 installs it while it downloads."},
	    {"finishing", "Finishing", Phase::Running, Look::Waiting, Tone::Busy, false, "The PS5 has the whole package and finishes the installation."},
	    {"needs_answer", "Needs your answer", Phase::Paused, Look::Failed, Tone::Bad, true, "Answer to install it, or take it off the list."},
	    {"held", "On hold", Phase::Paused, Look::Paused, Tone::Bad, true, "The base game was not installed."},
	    {"installed", "Installed", Phase::Installed, Look::Done, Tone::Good, false, "The PS5 confirms that it is installed."},
	    {"unconfirmed", "Not confirmed", Phase::Stopped, Look::Waiting, Tone::Busy, true, "Check on the PS5 whether it is installed."},
	    {"failed", "Install failed", Phase::Failed, Look::Failed, Tone::Bad, true, "The PS5 did not install it."},
	    {"stopped", "Stopped", Phase::Stopped, Look::Paused, Tone::Bad, false, "It was stopped before it was installed."},
	};
	it.label = s;
	it.phase = Phase::Stopped;
	const std::string error = j.str("error");
	it.note = !error.empty() ? error : it.questions.empty() ? std::string() : it.questions[0];
	for (const State &state : kStates)
		if (s == state.raw) {
			it.label = state.label;
			it.phase = state.phase;
			it.look = state.look;
			it.tone = state.tone;
			it.attention = state.attention;
			if (it.note.empty())
				it.note = state.note;
		}
	if (it.running) {
		// A low number of connections looks like a fault unless it says why: the PS5 has enough waiting for it
		const int64_t conns = j.integer("conns"), ahead = static_cast<int64_t>(j.number("ahead"));
		if (conns > 0)
			it.connections = joined({std::to_string(j.integer("conns_busy")) + " of " + std::to_string(conns) + (conns == 1 ? " connection" : " connections"),
			                         ahead > 0 ? format_bytes(ahead) + " ready" : std::string()});
		const bool ps5 = j.str("pace") == "ps5";
		if (ps5 || j.str("pace") == "download") {
			it.waits = ps5 ? "waiting for the PS5" : "waiting for the download";
			if (error.empty() && it.questions.empty())
				it.note = ps5 ? "The PS5 installer sets the pace." : "The download sets the pace.";
		}
	}
	it.eta = eta_of(it.total, it.done, it.speed, it.running);
	it.metrics = it.total > 0 ? format_bytes(it.done) + " / " + format_bytes(it.total) : it.done > 0 ? format_bytes(it.done) : std::string("Size unavailable");
	if (it.running)
		it.pace = joined({it.speed > 0 ? format_speed(it.speed) : std::string(), it.eta >= 0 ? left_text(it.eta) : std::string()});
	it.details = joined({j.str("content_id"), j.integer("report_age_s") > 60 ? "Last installer request " + format_eta(j.integer("report_age_s")) + " ago" : std::string()});
	return it;
}

std::vector<Item> items_of(const Snapshot &snapshot) {
	std::vector<Item> items;
	for (const json::Value &job : snapshot.jobs.value["jobs"].items())
		items.push_back(job_item(job));
	for (const json::Value &stream : snapshot.streams.value["streams"].items())
		if (!stream.str("install").empty())  // the web page lists only entries that have an install state
			items.push_back(install_item(stream));
	return items;
}

std::vector<Item> downloads_of(const std::vector<Item> &items) {
	std::vector<Item> out;
	std::copy_if(items.begin(), items.end(), std::back_inserter(out), [](const Item &it) { return !it.install; });
	return out;
}

std::vector<Item> installs_of(const std::vector<Item> &items) {
	static const char *const order[] = {"installing", "finishing", "starting", "needs_answer", "waiting", "held", "unconfirmed", "failed", "stopped"};
	const auto rank = [](const Item &it) {
		return it.raw == "installed" ? std::size(order) + 1 : static_cast<size_t>(std::find(std::begin(order), std::end(order), it.raw) - std::begin(order));
	};
	std::vector<Item> out;
	std::copy_if(items.begin(), items.end(), std::back_inserter(out), [](const Item &it) { return it.install && !it.local; });
	std::stable_sort(out.begin(), out.end(), [&](const Item &a, const Item &b) { return rank(a) < rank(b); });
	return out;
}

namespace {
std::string at_text(const Item &it, const char *lead) {
	if (it.total > 0)
		return std::string(lead) + " " + format_bytes(it.done) + " of " + format_bytes(it.total);
	return it.done > 0 ? std::string(lead) + " " + format_bytes(it.done) : std::string();
}
} // namespace

Explanation explain(const Item &it) {
	Explanation e;
	e.detail = it.note;
	if (it.install) {
		e.heading = it.label;
		if (it.raw == "installing")
			e = {it.label, it.metrics, it.connections, it.note};
		else if (it.raw == "waiting" || it.raw == "starting" || it.raw == "finishing")
			e = {it.label, "", "", it.note};
		else if (it.raw == "needs_answer")
			e.hint = "Answer to install it. The others go on meanwhile.";
		else if (it.raw == "installed")
			e.hint = "Removing it from the list does not uninstall it.";
		else if (it.raw == "held")
			e.hint = "It installs by itself once its base game is installed.";
		else if (it.raw == "unconfirmed")
			e.hint = "Look on the PS5's home screen. If it is not there, install it again.";
		else if (it.raw == "failed" || it.raw == "stopped") {
			e.summary = at_text(it, "Stopped at");
			e.hint = it.raw == "failed" ? "Install it again from your library, or download the file instead." : "Install it again from your library.";
		}
		return e;
	}
	if (it.image_saved && it.busy)
		e = {"Registering image", "The image is saved.", it.note, "Keep the drive connected."};
	else if (it.image_saved && it.failed)
		e = {"Registration failed", "The image is saved.", it.note, "Retry registers the saved image without downloading it again."};
	else if (it.image_install && it.complete)
		e = {"Image registered", format_bytes(it.total), it.note, "Removing this entry keeps the image on its drive."};
	else if (it.image_install && it.nospace)
		e = {"Not enough space", at_text(it, "Stopped at"), it.note, "Free space on this drive and retry."};
	else if (it.waiting_parts)
		e = {"Waiting for archive parts", "", "", "It continues when the other parts are downloaded."};
	else if (it.needpass)
		e = {"Password needed", "", it.note.empty() ? std::string("The archive needs a password.") : it.note, "Enter the password and unpacking continues."};
	else if (it.nospace)
		e = {"Not enough space", at_text(it, "Stopped at"), it.note,
		     "Free some space on the PS5, or choose another drive."};
	else if (it.failed)
		e = {"Download failed", at_text(it, "Stopped at"), it.note, "Retry tries again from where it stopped."};
	else if (it.raw == "paused")
		e = {"Paused", at_text(it, "Paused at"), "", "Resume continues from where it stopped."};
	else if (it.raw == "queued")
		e = {"Waiting in line", "", "", "It starts as soon as a download slot is free."};
	else if (it.raw == "starting")
		e = {"Starting", "", "", "Connecting to the server."};
	else if (it.raw == "unpacking")
		e = {"Unpacking", it.metrics, "", "The files are being extracted."};
	else if (it.raw == "moving")
		e = {"Moving files", it.metrics, "", "The files are being moved to their folder."};
	else if (it.raw == "done" && it.complete)
		e = {"Finished", it.total > 0 ? format_bytes(it.total) + " downloaded" : std::string("Downloaded"), "", "Removing it from the list keeps the saved files."};
	else if (it.raw == "cancelled")
		e = {"Cancelled", at_text(it, "Stopped at"), "", "Add it again from your provider to start over."};
	else
		e = {it.label, it.metrics, it.note, ""};
	return e;
}

std::vector<Item> ordered(const std::vector<Item> &items) {
	std::vector<Item> active, other_jobs, other_installs, paused;
	for (const Item &it : items)
		if (it.install)
			(it.active ? active : other_installs).push_back(it);
	for (const Item &it : items) {
		if (it.install)
			continue;
		if (one_of(it.raw, {"starting", "downloading", "unpacking", "moving"}))
			active.push_back(it);
		else if (it.raw == "paused")
			paused.push_back(it);
		else
			other_jobs.push_back(it);
	}
	std::vector<Item> out = std::move(active);
	out.insert(out.end(), other_jobs.begin(), other_jobs.end());
	out.insert(out.end(), other_installs.begin(), other_installs.end());
	out.insert(out.end(), paused.begin(), paused.end());
	return out;
}

bool matches(const Item &item, Filter filter) {
	switch (filter) {
	case Filter::Active: return item.active;  // what the header counts: queued ones are not active
	case Filter::Attention: return item.attention;
	case Filter::All: break;
	}
	return true;
}

Counts counts_of(const std::vector<Item> &items) {
	Counts c;
	for (const Item &it : items) {
		c.total++;
		if (it.active)
			c.running++;
		else if (it.phase == Phase::Queued && it.raw == (it.install ? "waiting" : "queued"))
			c.queued++;
		if (it.attention)
			c.attention++;
		if (it.install ? it.raw == "installed" : it.raw == "done" && it.complete)
			c.finished++;
		if (it.running)
			c.speed += it.speed;  // downloading jobs and installs with a measured speed: what the strip adds up
	}
	return c;
}

// ---------- actions ----------

namespace {
Action make(ActionKind kind, const char *label, bool danger = false) {
	Action a;
	a.kind = kind;
	a.label = label;
	a.danger = danger;
	return a;
}
} // namespace

std::vector<Action> actions_for(const Item &item, bool folder_picker, bool installable) {
	std::vector<Action> out;
	if (item.deleting)
		return out;   // the files are going: wait for the answer
	if (installable && !item.image_install && !item.install && item.phase == Phase::Done)
		out.push_back(make(ActionKind::Install, "Install"));
	if (item.install) {
		if (item.busy) {
			Action a = make(ActionKind::Stop, "Stop", true);
			a.confirm = true;
			a.heading = "Stop this install?";
			a.body = "The PS5 stops getting this package. Its unfinished installation must be removed on the console.";
			a.yes = "Stop";
			a.no = "Keep going";
			out.push_back(a);
		} else {
			if (item.raw == "needs_answer") {
				Action a = make(ActionKind::Answer, "Answer");
				a.confirm = true;
				a.heading = "Install on the PS5?";
				for (const std::string &q : item.questions)
					a.body += (a.body.empty() ? "" : " ") + q;
				a.yes = "Install";
				a.no = "Don't install";
				out.push_back(a);
			}
			out.push_back(make(ActionKind::Remove, "Remove from list"));
		}
	} else {
		if (item.raw == "queued") {
			out.push_back(make(ActionKind::QueueTop, "Move to top"));
			out.push_back(make(ActionKind::QueueUp, "Move up"));
			out.push_back(make(ActionKind::QueueDown, "Move down"));
		}
		if (item.needpass)
			out.push_back(make(ActionKind::Password, "Enter password"));
		if (!item.image_install && folder_picker && (item.nospace || item.raw == "paused"))
			out.push_back(make(ActionKind::Move, item.nospace ? "Choose another drive" : "Choose another folder"));
		if (item.busy && !item.post && !item.image_saved)
			out.push_back(make(ActionKind::Pause, "Pause"));
		if (one_of(item.raw, {"paused", "failed", "cancelled"}) && !(item.image_install && item.raw == "cancelled") && !item.needpass)
			out.push_back(make(ActionKind::Resume, item.raw == "failed" ? "Retry" : "Resume"));
		if (!item.image_saved && (item.busy || item.raw == "paused" || item.raw == "failed")) {
			Action a = make(ActionKind::Cancel, "Cancel", true);
			a.confirm = true;
			if (item.post) {
				a.heading = "Stop this operation?";
				a.body = "Files already extracted or moved are kept. The current partial download is removed.";
				a.yes = "Stop it";
				a.no = "Keep going";
			} else {
				a.heading = "Cancel this download?";
				a.body = "The partial file is deleted.";
				a.yes = "Cancel download";
				a.no = "Keep it";
			}
			out.push_back(a);
		}
		if (!item.busy && (!item.image_install || item.complete || item.raw == "cancelled"))
			out.push_back(make(ActionKind::Remove, "Remove from list"));
		if (can_delete_files(item)) {
			// the question is made when it is asked (it names the size, and whether the game is installed: the Install list knows)
			Action a = make(ActionKind::DeleteFiles, "Delete downloaded files", true);
			a.confirm = true;
			out.push_back(a);
		}
	}
	// ✕ on the card: password first, then another drive for a job stopped for space (a paused one resumes), then Resume or Retry,
	// then Pause, then Answer, then Remove, then Stop
	for (ActionKind want : {ActionKind::Install, ActionKind::Password, ActionKind::Move, ActionKind::Resume, ActionKind::Pause, ActionKind::Answer, ActionKind::Remove, ActionKind::Stop}) {
		auto it = std::find_if(out.begin(), out.end(), [&](const Action &a) { return a.kind == want && (want != ActionKind::Move || item.nospace); });
		if (it != out.end()) {
			it->primary = true;
			break;
		}
	}
	return out;
}

bool can_delete_files(const Item &item) {
	return !item.image_install && !item.install && !item.busy && !item.deleting && one_of(item.raw, {"done", "paused", "failed"});
}

const Action *primary_action(const std::vector<Action> &actions) {
	for (const Action &a : actions)
		if (a.primary)
			return &a;
	return nullptr;
}

Request request_for(const Item &item, ActionKind kind, const std::string &text) {
	switch (kind) {
	case ActionKind::QueueTop:
	case ActionKind::QueueUp:
	case ActionKind::QueueDown: {
		auto request = api::job_action("order", item.id);
		request.form.emplace_back("to", kind == ActionKind::QueueTop ? "top" : kind == ActionKind::QueueUp ? "up" : "down");
		return request;
	}
	case ActionKind::Pause: return api::job_action("pause", item.id);
	case ActionKind::Resume: return api::job_action("resume", item.id);
	case ActionKind::Cancel: return api::job_action("cancel", item.id);
	case ActionKind::Password: return api::job_password(item.id, text);
	case ActionKind::Move: return api::job_move(item.id, text);
	case ActionKind::Stop: return api::stream_remove(item.sid, true);
	case ActionKind::Answer: return api::install_answer(item.sid, text == "1");
	case ActionKind::Install: return Request{};   // it opens the Install section; nothing goes to the service
	case ActionKind::DeleteFiles: return api::installs_delete_job(item.id, text);   // text: the token of the question the user said yes to
	case ActionKind::Remove: break;
	}
	return item.install ? api::stream_remove(item.sid, false) : api::job_action("remove", item.id);
}

Request delete_preview_request(const Item &item) { return api::installs_delete_job_preview(item.id); }

Request clear_request() { return api::job_action("clear", 0); }

// ---------- rate ----------

float rate_class(int64_t bytes_per_second) {
	if (bytes_per_second <= 0)
		return 0.0f;
	const double t = (std::log10(static_cast<double>(bytes_per_second)) - std::log10(1.0e5)) / (std::log10(1.5e8) - std::log10(1.0e5));
	return static_cast<float>(std::clamp(t, 0.0, 1.0));
}

float shimmer_speed(int64_t bytes_per_second) {
	if (bytes_per_second <= 0)
		return 0.0f;
	return 36.0f + 364.0f * rate_class(bytes_per_second);
}

double chart_ceiling(double value) {
	const double v = std::max(value, 1.0e6);
	const double base = std::pow(10.0, std::floor(std::log10(v)));
	for (double m : {1.0, 1.5, 2.0, 3.0, 5.0, 7.5, 10.0})
		if (m * base >= v * 0.9999999)
			return m * base;
	return 10.0 * base;
}

} // namespace dm::dl
