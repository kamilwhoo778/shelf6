#include "installs.hpp"

#include "transitions.hpp"

#include <algorithm>

namespace dm::inst {

namespace {

constexpr const char *kDot = "  \xC2\xB7  ";
constexpr int64_t kGiB = int64_t(1) << 30;

Source source_of(const std::string &s) { return s == "folder" ? Source::Folder : s == "image" ? Source::Image : Source::Pkg; }
Kind kind_of(const std::string &s) { return s == "base" ? Kind::Base : s == "patch" ? Kind::Patch : s == "dlc" ? Kind::Dlc : Kind::Unknown; }

State state_of(const std::string &s) {
	if (s == "starting") return State::Starting;
	if (s == "queued") return State::Queued;
	if (s == "installing") return State::Installing;
	if (s == "installed") return State::Installed;
	if (s == "failed") return State::Failed;
	return State::Ready;
}

Cleanup cleanup_of(const std::string &s) { return s == "pending" ? Cleanup::Pending : s == "deleted" ? Cleanup::Deleted : s == "kept" ? Cleanup::Kept : Cleanup::Off; }

// The file name without its folder and its extension, dots between words left as spaces
std::string plain_name(const std::string &name) {
	std::string base = name;
	const size_t slash = base.find_last_of('/');
	if (slash != std::string::npos)
		base = base.substr(slash + 1);
	const size_t dot = base.find_last_of('.');
	if (dot != std::string::npos && dot > 0 && base.size() - dot <= 8)
		base.resize(dot);
	for (char &c : base)
		if (c == '.' || c == '_')
			c = ' ';
	return base;
}

bool ready_to_install(const Item &it) {
	return it.state == State::Ready && it.can_install && !it.already_installed && !it.newer_installed && !it.removed();
}

} // namespace

Item parse_item(const json::Value &j) {
	Item it;
	it.path = j.str("path");
	it.name = j.str("name");
	it.job_id = static_cast<int>(j.integer("job_id"));
	it.source = source_of(j.str("source_type"));
	it.title_id = j.str("title_id");
	it.title_name = j.str("title_name");
	it.content_id = j.str("content_id");
	it.kind = kind_of(j.str("kind"));
	it.version = j.str("version");
	it.size = j.integer("size");
	it.has_icon = j.flag("has_icon");
	it.icon_revision = j.str("icon_revision");
	it.state = state_of(j.str("state"));
	it.error = j.str("error");
	it.note = j.str("note");
	it.done = j["progress"].integer("done");
	it.total = j["progress"].integer("total");
	it.destination = j.str("destination");
	it.already_installed = j.flag("already_installed");
	it.newer_installed = j.flag("newer_installed");
	it.installed_version = j.str("installed_version");
	it.base_missing = j.flag("base_missing");
	it.base_path = j.str("base_path");
	it.warning = j.str("warning");
	it.can_install = j.has("can_install") ? j.flag("can_install") : true;
	it.via = j.str("via");
	it.cleanup = cleanup_of(j.str("cleanup"));
	it.deleted_after_install = j.flag("deleted_after_install");
	it.confirmed = j.flag("confirmed");
	it.kept_reason = j.str("kept_reason");
	return it;
}

Installs parse_installs(const json::Value &doc) {
	Installs out;
	if (!doc.is_object())
		return out;
	out.known = true;
	out.revision = doc.integer("revision");
	const json::Value &smp = doc["smp"];
	out.smp.known = smp.is_object();
	out.smp.available = smp.flag("available");
	out.smp.version = smp.str("version");
	out.smp.pkg_install = smp.flag("pkg_install");
	out.smp.install_game_source = smp.flag("install_game_source");
	out.smp.error = smp.str("error");
	out.smp.message = smp.str("message");
	const json::Value &settings = doc["settings"];
	out.settings.auto_install = settings.flag("auto_install");
	out.settings.delete_after_install = settings.flag("delete_after_install");
	out.settings.install_destination = settings.str("install_destination");
	for (const json::Value &item : doc["items"].items())
		out.items.push_back(parse_item(item));
	out.installing = static_cast<int>(doc.integer("installing"));
	const json::Value &queue = doc["queue"];
	if (queue.is_object()) {
		out.queue.known = true;
		out.queue.running = queue.flag("running");
		out.queue.completed = static_cast<int>(queue.integer("completed"));
		out.queue.total = static_cast<int>(queue.integer("total"));
		for (const json::Value &e : queue["entries"].items()) {
			QueueEntry q;
			q.path = e.str("path");
			q.title_id = e.str("title_id");
			q.title_name = e.str("title_name");
			q.version = e.str("version");
			q.kind = kind_of(e.str("kind"));
			q.size = e.integer("size");
			out.queue.entries.push_back(std::move(q));
		}
	}
	const json::Value &cur = doc["current"];
	if (cur.is_object()) {
		out.current.known = true;
		out.current.active = cur.flag("active");
		out.current.cancellable = cur.flag("cancellable");
		out.current.state = cur.str("state");
		out.current.operation = cur.str("operation");
		out.current.title_id = cur.str("title_id");
		out.current.title_name = cur.str("title_name");
		out.current.source = cur.str("source");
		out.current.destination = cur.str("destination");
		out.current.error = cur.str("error");
		out.current.total_bytes = cur.integer("total_bytes");
		out.current.processed_bytes = cur.integer("processed_bytes");
		out.current.percent = cur.has("progress_percent") ? static_cast<int>(std::clamp<int64_t>(cur.integer("progress_percent"), 0, 100)) : -1;
		out.current.speed = cur.integer("speed");
	}
	return out;
}

// ---------- what the title keeps ----------

bool InstallsMonitor::observe(const Snapshot &snapshot) {
	if (!snapshot.installs.has())
		return false;
	if (snapshot.installs_answers == answers_ && snapshot.installs.at_ms == at_ms_ && revision_ != 0)
		return false;
	answers_ = snapshot.installs_answers;
	at_ms_ = snapshot.installs.at_ms;
	value_ = parse_installs(snapshot.installs.value);
	revision_++;
	return true;
}

std::vector<const Item *> InstallsMonitor::items_of_job(int job_id) const {
	std::vector<const Item *> out;
	for (const Item &it : value_.items)
		if (it.job_id == job_id)
			out.push_back(&it);
	return out;
}

bool InstallsMonitor::job_installable(int job_id) const {
	for (const Item &it : value_.items)
		if (it.job_id == job_id && !it.removed())
			return true;   // listed and not cleaned up: the Install section can show it (and install it again)
	return false;
}

// ---------- words ----------

std::string title_of(const Item &item) {
	if (!item.title_name.empty())
		return item.title_name;
	const std::string plain = plain_name(item.name.empty() ? item.path : item.name);
	return plain.empty() ? std::string("Unnamed") : plain;
}

std::string kind_label(const Item &item) {
	if (item.source == Source::Folder)
		return item.kind == Kind::Unknown ? "Game folder" : item.kind == Kind::Patch ? "Patch folder" : item.kind == Kind::Dlc ? "DLC folder" : "Game folder";
	if (item.source == Source::Image)
		return "Disk image";
	switch (item.kind) {
	case Kind::Base: return "Base game";
	case Kind::Patch: return "Patch";
	case Kind::Dlc: return "DLC";
	case Kind::Unknown: break;
	}
	return "Package";
}

std::string meta_line(const Item &item) {
	std::string out = kind_label(item);
	if (!item.version.empty())
		out += std::string(kDot) + item.version;
	if (item.size > 0)
		out += std::string(kDot) + format_bytes(item.size);
	return out;
}

Words words_of(const Item &item, double fraction) {
	Words w;
	if (item.removed()) {
		w.chip = "Cleaned up";
		w.tone = Tone::Good;
		w.detail = "Installed and cleaned up";
		w.hint = "The downloaded files were removed once the installation was confirmed.";
		return w;
	}
	switch (item.state) {
	case State::Installed:
		w.chip = "Installed";
		w.tone = Tone::Good;
		if (item.cleanup == Cleanup::Kept)
			w.detail = item.kept_reason.empty() ? std::string("Installed, files kept") : "Installed, files kept: " + item.kept_reason;
		else if (item.cleanup == Cleanup::Pending)
			w.detail = "Installed. Checking before the files are removed";
		else
			w.detail = "Installed";
		return w;
	case State::Failed:
		w.chip = "Failed";
		w.tone = Tone::Bad;
		w.detail = item.error.empty() ? std::string("The install did not finish.") : item.error;
		w.hint = "Your files are kept. Retry tries again.";
		return w;
	case State::Installing: {
		w.tone = Tone::Busy;
		if (fraction >= 0.0) {
			const int pct = static_cast<int>(std::min(100.0, fraction * 100.0));
			w.chip = "Installing " + std::to_string(pct) + "%";
		} else {
			w.chip = "Installing";
		}
		w.detail = "Installing";
		return w;
	}
	case State::Queued:
		w.chip = "Waiting";
		w.tone = Tone::Busy;
		w.detail = "Waiting in the install queue";
		return w;
	case State::Starting:
		w.chip = "Starting";
		w.tone = Tone::Busy;
		w.detail = "Starting the install";
		return w;
	case State::Ready: break;
	}
	if (item.already_installed || item.newer_installed) {
		w.chip = item.newer_installed ? "Newer installed" : "Installed";
		w.tone = Tone::Good;
		if (item.newer_installed)
			w.detail = item.installed_version.empty() ? std::string("A newer version is already installed") : "A newer version (" + item.installed_version + ") is already installed";
		else
			w.detail = item.installed_version.empty() ? std::string("Already installed") : "Version " + item.installed_version + " is already installed";
		return w;
	}
	if (!item.can_install) {
		w.chip = "Needs ShadowMountPlus";
		w.tone = Tone::Warning;
		w.detail = item.folder_or_image() ? std::string("Installing game folders and images needs ShadowMountPlus.") : std::string("This cannot be installed right now.");
		return w;
	}
	if (item.base_missing) {
		w.chip = "Needs the base game";
		w.tone = Tone::Warning;
		w.detail = item.warning.empty() ? std::string("The base game is not installed.") : item.warning;
		if (!item.base_path.empty())
			w.hint = "The base game is in your downloads: it can be installed first.";
		return w;
	}
	w.chip = "Ready";
	w.tone = Tone::Busy;
	w.detail = item.folder_or_image() ? "Ready to add to your library" : "Ready to install";
	if (!item.warning.empty())
		w.hint = item.warning;
	return w;
}

double fraction_of(const Installs &installs, const Item &item) {
	if (item.state != State::Installing)
		return -1.0;
	if (item.total > 0)
		return std::clamp(static_cast<double>(item.done) / static_cast<double>(item.total), 0.0, 1.0);
	if (installs.current.known && installs.current.active && installs.current.percent >= 0 && !item.title_id.empty() && installs.current.title_id == item.title_id)
		return installs.current.percent / 100.0;
	return -1.0;
}

Action action_for(const Item &item) {
	Action a;
	if (item.removed()) {
		a.reason = "Its files were removed after the install, so it cannot be installed again.";
		return a;
	}
	if (item.busy()) {
		a.kind = ActionKind::Cancel;
		a.label = "Cancel install";
		return a;
	}
	const bool again = item.state == State::Installed || item.already_installed || item.newer_installed;
	const bool library = item.folder_or_image();
	if (item.state == State::Failed) {
		a.kind = ActionKind::Retry;
		a.label = "Retry";
	} else if (again) {
		a.kind = library ? ActionKind::AddAgain : ActionKind::InstallAgain;
		a.label = library ? "Add again" : "Install again";
	} else {
		a.kind = library ? ActionKind::AddToLibrary : ActionKind::Install;
		a.label = library ? "Add to library" : "Install";
	}
	if (!item.can_install) {
		a.enabled = false;
		a.reason = library ? "Installing game folders and images needs ShadowMountPlus." : "This cannot be installed right now.";
	}
	return a;
}

namespace {
int rank_of(const Item &it) {
	if (it.removed()) return 7;
	switch (it.state) {
	case State::Installing: return 0;
	case State::Starting: return 1;
	case State::Queued: return 2;
	case State::Failed: return 4;
	case State::Installed: return 6;
	case State::Ready: break;
	}
	return ready_to_install(it) ? 3 : 5;
}
} // namespace

std::vector<Item> ordered(const std::vector<Item> &items) {
	std::vector<Item> out = items;
	std::stable_sort(out.begin(), out.end(), [](const Item &a, const Item &b) { return rank_of(a) < rank_of(b); });
	return out;
}

Counts counts_of(const std::vector<Item> &items) {
	Counts c;
	for (const Item &it : items) {
		c.total++;
		if (it.removed() || it.state == State::Installed || it.already_installed || it.newer_installed)
			c.installed++;
		else if (it.state == State::Failed)
			c.failed++;
		else if (it.busy()) {
			c.busy++;
			(it.state == State::Queued ? c.waiting : c.running)++;
		} else if (ready_to_install(it)) {
			(it.base_missing ? c.needs_base : c.ready)++;
		}
	}
	return c;
}

std::string status_line(const Counts &c) {
	std::string out;
	const auto add = [&](const std::string &part) {
		if (!out.empty())
			out += kDot;
		out += part;
	};
	if (c.ready > 0)
		add(std::to_string(c.ready) + " ready to install");
	if (c.running > 0)
		add(std::to_string(c.running) + " installing");
	if (c.waiting > 0)
		add(std::to_string(c.waiting) + " waiting");
	if (c.needs_base > 0)
		add(std::to_string(c.needs_base) + (c.needs_base == 1 ? " needs its base game" : " need their base game"));
	if (c.failed > 0)
		add(std::to_string(c.failed) + " failed");
	if (out.empty())
		out = c.installed > 0 ? "Everything is installed" : "Nothing to install";
	return out;
}

InstallActivity activity_of(const Counts &c) {
	InstallActivity a;
	a.running = c.running;
	a.waiting = c.waiting;
	return a;
}

// ---------- ShadowMountPlus ----------

std::string smp_requirement(const Smp &smp, int answers) {
	if (!smp.known)
		return std::string();
	if (smp.available)
		return smp.pkg_install ? std::string() : std::string("Needs a newer ShadowMountPlus");
	return answers >= 2 ? std::string("Needs ShadowMountPlus") : std::string();
}

Banner banner_of(const Smp &smp, bool settled) {
	Banner b;
	if (!smp.known)
		return b;
	if (!smp.available) {
		if (!settled)
			return b;
		b.show = true;
		b.problem = true;
		b.title = "ShadowMountPlus was not found";
		b.body = "Packages still install through the console's installer. Game folders and images need ShadowMountPlus.";
		return b;
	}
	if (smp.pkg_install && smp.install_game_source)
		return b;
	b.show = true;
	if (!smp.pkg_install && !smp.install_game_source) {
		b.title = "This ShadowMountPlus cannot install anything from here";
		b.body = "Update it to install packages, game folders and images.";
	} else if (!smp.pkg_install) {
		b.title = "This ShadowMountPlus cannot install packages";
		b.body = "Packages install through the console's installer instead. Game folders and images still work.";
	} else {
		b.title = "This ShadowMountPlus cannot add game folders and images";
		b.body = "Update it to add them. Packages install as usual.";
	}
	if (!smp.version.empty())
		b.body += " Version " + smp.version + " is running.";
	return b;
}

// ---------- drives ----------

Destinations parse_destinations(const json::Value &doc) {
	Destinations d;
	if (!doc.is_object())
		return d;
	d.known = true;
	d.available = doc.flag("available", true);
	d.selected = doc.str("selected");
	d.error = doc.str("error");
	for (const json::Value &j : doc["destinations"].items()) {
		Drive v;
		v.id = j.str("id");
		v.label = j.str("label");
		v.path = j.str("path");
		v.exists = j.flag("exists");
		v.free = j.integer("free");
		v.total = j.integer("total");
		v.read_only = j.flag("read_only");
		d.drives.push_back(std::move(v));
	}
	return d;
}

int64_t room_needed(int64_t size) { return size + size / 20 + kGiB; }

bool fits(const Drive &drive, int64_t size) { return !drive.read_only && drive.free >= room_needed(size); }

int selected_index(const Destinations &d) {
	for (size_t i = 0; i < d.drives.size(); i++)
		if (d.drives[i].path == d.selected)
			return static_cast<int>(i);
	return 0;
}

// ---------- Ready to install ----------

void ReadyWatcher::expect(int job_id, int64_t now_ms) {
	if (told_.count(job_id) || waiting_.count(job_id))
		return;
	waiting_[job_id] = now_ms + kWaitMs;
}

std::vector<std::string> ReadyWatcher::observe(const Installs &installs, int64_t now_ms) {
	std::vector<std::string> out;
	for (auto it = waiting_.begin(); it != waiting_.end();) {
		const int job = it->first;
		std::vector<const Item *> listed, ready;
		for (const Item &item : installs.items)
			if (item.job_id == job) {
				listed.push_back(&item);
				if (ready_to_install(item))
					ready.push_back(&item);
			}
		if (!ready.empty()) {
			const std::string first = short_name(title_of(*ready.front()), 36);
			out.push_back(ready.size() == 1 ? first + " is ready to install."
			                                 : first + " and " + std::to_string(ready.size() - 1) + " more are ready to install.");
			told_.insert(job);
			it = waiting_.erase(it);
		} else if (!listed.empty() || now_ms >= it->second) {
			// its items are here and none wants an install (the service did it, or it is installed), or nothing came
			told_.insert(job);
			it = waiting_.erase(it);
		} else {
			++it;
		}
	}
	return out;
}

// ---------- refusals and the flow ----------

Refusal refusal_of(const Reply &reply) {
	Refusal r;
	if (reply.ok)
		return r;
	r.code = reply.json.str("code");
	r.sentence = reply.unreachable ? std::string("The Debrid Manager service did not answer.") : reply.error;
	if (r.sentence.empty())
		r.sentence = "That did not work.";
	if (reply.json.flag("needs_confirmation"))
		r.kind = Refusal::Kind::Confirm;
	else if (reply.json.flag("offer_base_first"))
		r.kind = Refusal::Kind::BaseFirst;
	else
		r.kind = Refusal::Kind::Message;
	r.base_path = reply.json.str("base_path");
	return r;
}

void InstallFlow::send(const std::string &path, const std::string &destination, bool confirm, bool base_first) {
	asking_++;
	router_.submit(api::installs_add(path, destination, confirm, base_first), [this](const ActionResult &result) {
		asking_--;
		if (result.reply.ok) {
			accepted_ = true;
			return;
		}
		const Refusal refusal = refusal_of(result.reply);
		switch (refusal.kind) {
		case Refusal::Kind::Confirm:
			prompt_.open = true;
			prompt_.heading = refusal.code == "older" ? "Install an older version?" : refusal.code == "already_installed" ? "Install it again?" : "Install it anyway?";
			prompt_.body = refusal.sentence;
			prompt_.yes = "Install";
			prompt_.no = "Cancel";
			prompt_.no_first = true;
			pending_ = Ask::Confirm;
			break;
		case Refusal::Kind::BaseFirst:
			prompt_.open = true;
			prompt_.heading = refusal.sentence;
			prompt_.body = "The base game is in your downloads. It can be installed first, then this one.";
			prompt_.yes = "Install the base game first";
			prompt_.no = "Cancel";
			pending_ = Ask::BaseFirst;
			base_path_ = refusal.base_path;
			break;
		default:
			pending_ = Ask::None;
			toasts_.push(refusal.sentence, ToastKind::Error, 7.0f);
			break;
		}
	});
}

void InstallFlow::add(const Item &item, const std::string &destination) {
	path_ = item.path;
	destination_ = item.folder_or_image() ? destination : std::string();
	confirmed_ = false;
	pending_ = Ask::None;
	prompt_ = Prompt();
	send(path_, destination_, false, false);
}

void InstallFlow::answer(bool yes) {
	const Ask kind = pending_;
	prompt_ = Prompt();
	pending_ = Ask::None;
	if (!yes)
		return;
	switch (kind) {
	case Ask::Confirm:
		confirmed_ = true;
		send(path_, destination_, true, false);
		break;
	case Ask::BaseFirst:
		send(path_, destination_, confirmed_, true);
		break;
	case Ask::CancelAll:
		cancel_all();
		break;
	case Ask::Dismiss: {
		ToastQueue &toasts = toasts_;
		router_.submit(api::installs_dismiss(path_), [this, &toasts](const ActionResult &r) {
			if (r.reply.ok) {
				accepted_ = true;   // the list is read again
				toasts.push("Taken off the list. The files are still on the console.", ToastKind::Info, 4.0f);
			} else {
				toasts.push(r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error.empty() ? "That did not work." : r.reply.error,
				            ToastKind::Error, 6.0f);
			}
		});
		break;
	}
	case Ask::None: break;
	}
}

void InstallFlow::ask_cancel_all(int count) {
	prompt_ = Prompt();
	prompt_.open = true;
	prompt_.heading = "Cancel all installs?";
	prompt_.body = (count == 1 ? std::string("One install is running or waiting.") : std::to_string(count) + " installs are running or waiting.") +
	               " Nothing is deleted: the files stay on the console and each one can be installed again.";
	prompt_.yes = "Cancel all";
	prompt_.no = "Keep installing";
	prompt_.no_first = true;
	prompt_.about_all = true;
	pending_ = Ask::CancelAll;
}

void InstallFlow::ask_dismiss(const Item &item) {
	path_ = item.path;
	prompt_ = Prompt();
	prompt_.open = true;
	prompt_.heading = "Take it off this list?";
	prompt_.body = "Only the entry goes. The downloaded files stay on the console and are not deleted.";
	prompt_.yes = "Take it off the list";
	prompt_.no = "Keep it";
	prompt_.no_first = true;
	pending_ = Ask::Dismiss;
}

void InstallFlow::cancel(const Item &item) {
	ToastQueue &toasts = toasts_;
	router_.submit(api::installs_cancel(item.path), [this, &toasts](const ActionResult &r) {
		if (r.reply.ok)
			accepted_ = true;
		else
			toasts.push(r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error.empty() ? "That did not work." : r.reply.error, ToastKind::Error, 6.0f);
	});
}

void InstallFlow::cancel_all() {
	ToastQueue &toasts = toasts_;
	router_.submit(api::installs_cancel(std::string()), [this, &toasts](const ActionResult &r) {
		if (r.reply.ok)
			accepted_ = true;
		else
			toasts.push(r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error.empty() ? "That did not work." : r.reply.error, ToastKind::Error, 6.0f);
	});
}

void InstallFlow::rescan() { router_.submit(api::installs_rescan(), [](const ActionResult &) {}); }

bool InstallFlow::take_accepted() {
	const bool a = accepted_;
	accepted_ = false;
	return a;
}

} // namespace dm::inst
