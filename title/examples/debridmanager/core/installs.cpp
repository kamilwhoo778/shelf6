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
	it.deleting = j.flag("deleting");
	it.partial = j.flag("partial");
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
	out.smp.kraken = smp.str("mounter") == "kraken";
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
	for (const json::Value &e : doc["deletes"].items()) {
		DeleteEntry d;
		d.epoch = static_cast<int>(e.integer("epoch"));
		d.id = static_cast<int>(e.integer("id"));
		d.state = e.str("state");
		d.kind = e.str("kind");
		d.name = e.str("name");
		d.path = e.str("path");
		for (const json::Value &job : e["jobs"].items())
			d.jobs.push_back(static_cast<int>(job.as_int()));
		d.freed = e.integer("freed");
		d.removed_jobs = static_cast<int>(e.integer("removed_jobs"));
		d.error = e.str("error");
		d.code = e.str("code");
		out.deletes.push_back(std::move(d));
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
	follow_deletes();
	return true;
}

std::vector<const Item *> InstallsMonitor::items_of_job(int job_id) const {
	std::vector<const Item *> out;
	for (const Item &it : value_.items)
		if (it.job_id == job_id)
			out.push_back(&it);
	return out;
}

void InstallsMonitor::expect_delete(int64_t key) {
	if ((key & 0xffffffffLL) > 0)
		pending_[key] = 0;
}

bool InstallsMonitor::job_deleting(int job_id) const {
	for (const DeleteEntry &d : value_.deletes)
		if (d.state == "deleting" && std::find(d.jobs.begin(), d.jobs.end(), job_id) != d.jobs.end())
			return true;
	return false;
}

std::vector<InstallsMonitor::DeleteNote> InstallsMonitor::take_delete_notes() {
	std::vector<DeleteNote> out;
	out.swap(notes_);
	return out;
}

// Each answer: a deletion that finished says how it went (once). One that the service no longer lists was lost when it restarted: after
// a few answers (its list may be older than the request that started it) that is said too, as the deletion did not finish. And a
// deletion that did not finish before the service stopped, which the service tells at its start (code "interrupted"), is said once
// even though this title never followed it.
void InstallsMonitor::follow_deletes() {
	// A deletion that did not finish before the service stopped is told by the service itself, once (by its key). The deletions this
	// title was following from before that stop are the same event: they are not told a second time.
	bool interrupted_told = false;
	for (const DeleteEntry &d : value_.deletes) {
		if (d.state != "failed" || d.code != "interrupted" || !told_.insert(d.key()).second)
			continue;
		DeleteNote n;
		n.ok = false;
		n.text = d.error.empty() ? std::string("A deletion did not finish before the service stopped. Some of the downloaded files may be left.") : d.error;
		notes_.push_back(n);
		interrupted_told = true;
	}
	for (auto it = pending_.begin(); it != pending_.end();) {
		const DeleteEntry *entry = nullptr;
		for (const DeleteEntry &d : value_.deletes)
			if (d.key() == it->first)
				entry = &d;
		if (!entry && interrupted_told && (it->first >> 32) != current_epoch()) {
			it = pending_.erase(it);   // of a run of the service that is gone, and it said so
			continue;
		}
		if (!entry) {
			if (++it->second >= 6) {
				DeleteNote n;
				n.ok = false;
				n.text = "The deletion did not finish. Some of the downloaded files may be left: look at the list and delete them again.";
				notes_.push_back(n);
				it = pending_.erase(it);
			} else {
				++it;
			}
			continue;
		}
		it->second = 0;
		if (entry->state == "done") {
			DeleteNote n;
			n.text = freed_text(entry->freed);
			notes_.push_back(n);
			it = pending_.erase(it);
		} else if (entry->state == "failed") {
			DeleteNote n;
			n.ok = false;
			n.text = entry->error.empty() ? std::string("The downloaded files could not be deleted.") : entry->error;
			notes_.push_back(n);
			it = pending_.erase(it);
		} else {
			++it;
		}
	}
}

// The run of the service whose entries the list carries now (0 when it lists none). Taking the last entry's epoch relies on the
// service giving every entry its own single epoch (one per start, interrupted entries included): it never lists entries of an
// earlier run under their old epoch.
int64_t InstallsMonitor::current_epoch() const {
	return value_.deletes.empty() ? 0 : value_.deletes.back().epoch;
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
	if (item.deleting) {
		w.chip = "Deleting...";
		w.tone = Tone::Busy;
		w.detail = "Deleting the downloaded files";
		w.hint = "The installed game, if there is one, stays on the console.";
		return w;
	}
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
		if (item.via == "kraken" && !item.note.empty()) {
			w.chip = "Registering";
			w.detail = item.note;
		}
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
		w.chip = "Needs a mounter";
		w.tone = Tone::Warning;
		w.detail = item.folder_or_image() ? std::string("Game folders and images need ShadowMountPlus or Kraken Mount.") : std::string("This cannot be installed right now.");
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
	if (item.deleting) {
		a.reason = "The downloaded files are being deleted.";
		return a;
	}
	if (item.removed()) {
		a.reason = "Its files were removed after the install, so it cannot be installed again.";
		return a;
	}
	if (item.busy()) {
		if (item.via == "kraken") {
			a.reason = item.note.empty() ? "Manage the copy in the Files tab of Kraken Mount." : item.note;
			return a;
		}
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
	if (item.partial) {
		a.enabled = false;
		a.reason = "Some of its files were deleted, so it is not complete. Delete the downloaded files, then download it again.";
	} else if (!item.can_install) {
		a.enabled = false;
		a.reason = library ? "Game folders and images need ShadowMountPlus or Kraken Mount." : "This cannot be installed right now.";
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

Counts with_streams(Counts c, const std::vector<dl::Item> &streams) {
	for (const dl::Item &it : streams) {
		c.total++;
		if (it.active)
			c.running++;
		else if (it.raw == "waiting")
			c.waiting++;
		else if (it.raw == "needs_answer")
			c.answers++;
		else if (it.raw == "held")
			c.needs_base++;
		else if (it.failed)
			c.failed++;
		else if (it.raw == "installed")
			c.installed++;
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
	if (c.answers > 0)
		add(std::to_string(c.answers) + (c.answers == 1 ? " needs your answer" : " need your answer"));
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
	if (!smp.known || smp.kraken)
		return std::string();
	if (smp.available)
		return smp.pkg_install ? std::string() : std::string("Needs a newer ShadowMountPlus");
	return answers >= 2 ? std::string("Needs a mounter") : std::string();
}

Banner banner_of(const Smp &smp, bool settled) {
	Banner b;
	if (!smp.known || smp.kraken)
		return b;
	if (!smp.available) {
		if (!settled)
			return b;
		b.show = true;
		b.problem = true;
		b.title = "No mounter found";
		b.body = "Packages still install through the console's installer. Game folders and images need ShadowMountPlus or Kraken Mount.";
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

Destinations parse_destinations(const json::Value &doc, bool images) {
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
		if (images) {
			if (!d.available || v.read_only || j.str("image_path").empty()) continue;
			if (v.path == d.selected) d.selected = j.str("image_path");
			v.path = j.str("image_path");
		}
		d.drives.push_back(std::move(v));
	}
	return d;
}

int64_t room_needed(int64_t size) { return size + size / 20 + kGiB; }

bool fits(const Drive &drive, int64_t size) { return !drive.read_only && drive.free >= room_needed(size); }

int follow_drive(const Destinations &before, int selected, const Destinations &after) {
	if (after.drives.empty()) return -1;
	if (!before.known) return selected_index(after);
	if (selected < 0 || selected >= static_cast<int>(before.drives.size())) return -1;
	for (size_t i = 0; i < after.drives.size(); ++i)
		if (after.drives[i].path == before.drives[selected].path) return static_cast<int>(i);
	return -1;
}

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

// ---------- cleaning up ----------

std::vector<Tidy> tidy_for(const Item &item) {
	std::vector<Tidy> out;
	Tidy remove;
	remove.kind = TidyKind::RemoveFromList;
	remove.label = "Remove from list";
	Tidy del;
	del.kind = TidyKind::DeleteFiles;
	del.label = "Delete downloaded files";
	if (item.deleting) {
		remove.enabled = del.enabled = false;
		remove.reason = del.reason = "The downloaded files are being deleted.";
	} else if (item.busy()) {
		remove.enabled = del.enabled = false;
		remove.reason = del.reason = "This is being installed. Cancel it first.";
	} else if (item.removed()) {
		del.enabled = false;
		del.reason = "The downloaded files are already gone.";
	}
	out.push_back(remove);
	out.push_back(del);
	return out;
}

bool installed_on_console(const Item &item) {
	return item.state == State::Installed || item.already_installed || item.newer_installed || item.removed();
}

std::vector<std::string> clearable_installed(const std::vector<Item> &items) {
	std::vector<std::string> paths;
	for (const Item &it : items)
		if (installed_on_console(it) && !it.busy() && !it.deleting)
			paths.push_back(it.path);
	return paths;
}

GameState game_state_of(const std::vector<const Item *> &items) {
	if (items.empty())
		return GameState::Unknown;
	for (const Item *it : items)
		if (installed_on_console(*it))
			return GameState::Installed;
	return GameState::NotInstalled;
}

namespace {
// 4213 -> "4,213"
std::string count_text(int64_t n) {
	std::string digits = std::to_string(n < 0 ? -n : n), out;
	for (size_t i = 0; i < digits.size(); i++) {
		if (i > 0 && (digits.size() - i) % 3 == 0)
			out += ',';
		out += digits[i];
	}
	return (n < 0 ? "-" : "") + out;
}
} // namespace

DeletePreview parse_delete_preview(const json::Value &doc) {
	DeletePreview p;
	if (!doc.is_object() || !doc.flag("ok") || doc.str("token").empty())
		return p;
	p.valid = true;
	p.token = doc.str("token");
	p.job = doc.str("kind") == "job";
	p.bytes = doc.integer("bytes");
	p.files = doc.integer("files");
	p.folders = doc.integer("folders");
	p.jobs = static_cast<int>(doc.integer("job_count"));
	p.items = static_cast<int>(doc.integer("item_count"));
	p.unpacked = doc.flag("unpacked");
	p.installed = doc.flag("installed");
	for (const json::Value &path : doc["paths"].items())
		p.paths.push_back(path.as_string());
	return p;
}

GameState scope_game_state(const DeletePreview &scope) {
	if (scope.items <= 0)
		return GameState::Unknown;
	return scope.installed ? GameState::Installed : GameState::NotInstalled;
}

GameState merged(GameState a, GameState b) {
	if (a == GameState::Installed || b == GameState::Installed)
		return GameState::Installed;
	if (a == GameState::NotInstalled || b == GameState::NotInstalled)
		return GameState::NotInstalled;
	return GameState::Unknown;
}

std::string delete_question(const std::string &name, const DeletePreview &scope, GameState listed) {
	const GameState game = merged(scope_game_state(scope), listed);
	std::string out = "Delete the downloaded files of " + short_name(name, 40) + ": ";
	out += scope.files == 1 ? std::string("1 file") : count_text(scope.files) + " files";
	if (scope.unpacked)
		out += " and the unpacked game";
	if (scope.bytes > 0)
		out += ", " + format_bytes(scope.bytes);
	if (scope.jobs > 1)
		out += ", shared by " + std::to_string(scope.jobs) + " downloads";
	out += "? ";
	switch (game) {
	case GameState::Installed: out += "The installed game stays on your console."; break;
	case GameState::NotInstalled: out += "It is not installed, so you would need to download it again."; break;
	case GameState::Unknown: out += "You would need to download it again."; break;
	}
	return out;
}

std::string freed_text(int64_t bytes) { return bytes > 0 ? "Freed " + format_bytes(bytes) : std::string("Deleted the downloaded files."); }

std::string failure_text(const Reply &reply) {
	if (reply.unreachable)
		return "The Debrid Manager service did not answer.";
	return reply.error.empty() ? "That did not work." : reply.error;
}

std::string delete_failure_text(const Reply &reply) {
	if (reply.unreachable)
		return "The deletion may not have started. Look at the list before you ask again.";
	return failure_text(reply);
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
			focus_.opened(prompt_.no_first);
			break;
		case Refusal::Kind::BaseFirst:
			prompt_.open = true;
			prompt_.heading = refusal.sentence;
			prompt_.body = "The base game is in your downloads. It can be installed first, then this one.";
			prompt_.yes = "Install the base game first";
			prompt_.no = "Cancel";
			pending_ = Ask::BaseFirst;
			base_path_ = refusal.base_path;
			focus_.opened(prompt_.no_first);
			break;
		default:
			pending_ = Ask::None;
			toasts_.push(refusal.sentence, ToastKind::Error, 7.0f);
			break;
		}
	});
}

bool InstallFlow::may_ask() {
	if (gate_.may_open())
		return true;
	toasts_.push("Wait a moment: the service is still checking what would be deleted.", ToastKind::Info, 4.0f);
	return false;
}

void InstallFlow::tick(float dt) {
	if (gate_.slow(dt))
		toasts_.push("Checking what would be deleted. A big folder takes a moment...", ToastKind::Info, 6.0f);
}

bool InstallFlow::press() {
	const bool yes = focus_.on_yes();
	answer(yes);
	return yes;
}

void InstallFlow::add(const Item &item, const std::string &destination) {
	if (!may_ask())
		return;
	path_ = item.path;
	destination_ = item.folder_or_image() ? destination : std::string();
	confirmed_ = false;
	pending_ = Ask::None;
	prompt_ = Prompt();
	send(path_, destination_, false, false);
}

void InstallFlow::answer(bool yes) {
	const Ask kind = pending_;
	close();
	if (!yes) {
		if (kind == Ask::Stream && stream_action_ == dl::ActionKind::Answer)
			send_stream(stream_, stream_action_, "0");   // no is an answer too
		return;
	}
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
	case Ask::DeleteFiles: {
		// exactly what the question said: the service refuses it when the files have changed since, and otherwise queues the deletion
		ToastQueue &toasts = toasts_;
		router_.submit(api::installs_delete(delete_path_, delete_token_), [this, &toasts](const ActionResult &r) {
			if (r.reply.ok) {
				accepted_ = true;   // the item shows "Deleting...": the list is read again, and the result comes with it
				deletes_.push_back(delete_key(r.reply.json.integer("epoch"), r.reply.json.integer("id")));
			} else {
				toasts.push(delete_failure_text(r.reply), ToastKind::Error, 7.0f);
			}
		});
		delete_token_.clear();
		delete_path_.clear();
		break;
	}
	case Ask::Stream: send_stream(stream_, stream_action_, "1"); break;
	case Ask::ClearInstalled: {
		// one dismissal for each; the answers are counted and one toast says how it went (each one deletes nothing)
		struct Tally {
			size_t left = 0;
			int taken = 0;
			bool files = false;
			std::string refused;
		};
		auto tally = std::make_shared<Tally>();
		tally->left = clear_paths_.size() + (clear_streams_ > 0);
		tally->files = !clear_paths_.empty();
		ToastQueue &toasts = toasts_;
		const auto taken = [this, &toasts, tally](int count) {
			return [this, &toasts, tally, count](const ActionResult &r) {
				if (r.reply.ok)
					tally->taken += count;
				else if (tally->refused.empty())
					tally->refused = failure_text(r.reply);
				if (--tally->left > 0)
					return;
				if (tally->taken > 0)
					accepted_ = true;
				if (!tally->refused.empty())
					toasts.push(tally->refused, ToastKind::Error, 6.0f);
				else
					toasts.push((tally->taken == 1 ? std::string("One installed item left the list. ") : std::to_string(tally->taken) + " installed items left the list. ") +
					                (tally->files ? "The files are still on the console." : tally->taken == 1 ? "The game is still installed." : "The games are still installed."),
					            ToastKind::Info, 4.0f);
			};
		};
		for (const std::string &path : clear_paths_)
			router_.submit(api::installs_dismiss(path), taken(1));
		if (clear_streams_ > 0)
			router_.submit(api::streams_clear(), taken(clear_streams_));
		clear_paths_.clear();
		clear_streams_ = 0;
		break;
	}
	case Ask::None: break;
	}
}

bool InstallFlow::ask_delete_files(const Item &item) {
	const std::vector<Tidy> tidy = tidy_for(item);
	for (const Tidy &t : tidy)
		if (t.kind == TidyKind::DeleteFiles && !t.enabled) {
			toasts_.push(t.reason, ToastKind::Info, 5.0f);
			return false;
		}
	if (prompt_.open) {
		toasts_.push("Answer the question first.", ToastKind::Info, 4.0f);
		return false;
	}
	if (!gate_.begin_preview()) {
		toasts_.push("Wait a moment: the service is still checking what would be deleted.", ToastKind::Info, 4.0f);
		return false;   // the service is still measuring the last one
	}
	// First what it would take, measured now (a large folder on a USB drive takes a while: tick() says so after a moment); then the question says it
	const std::string path = item.path;
	const std::string name = title_of(item);
	const bool installed = installed_on_console(item);
	ToastQueue &toasts = toasts_;
	router_.submit(api::installs_delete_preview(path), [this, &toasts, path, name, installed](const ActionResult &r) {
		gate_.end_preview();
		const DeletePreview scope = parse_delete_preview(r.reply.json);
		if (!r.reply.ok || !scope.valid) {
			toasts.push(failure_text(r.reply), ToastKind::Error, 7.0f);
			return;
		}
		if (!QuestionGate::may_show(prompt_.open)) {
			// another question came while it measured: this one does not take its place (it could be answered by a press meant for the other)
			toasts.push("Ask again to delete these files.", ToastKind::Info, 5.0f);
			return;
		}
		delete_token_ = scope.token;
		delete_path_ = path;
		prompt_ = Prompt();
		prompt_.open = true;
		prompt_.heading = "Delete downloaded files?";
		prompt_.body = delete_question(name, scope, installed ? GameState::Installed : GameState::NotInstalled);
		prompt_.yes = "Delete";
		prompt_.no = "Keep";
		prompt_.no_first = true;
		prompt_.about_all = true;   // the body names it
		prompt_.danger = true;
		pending_ = Ask::DeleteFiles;
		focus_.opened(prompt_.no_first);
	});
	return true;
}

std::vector<int64_t> InstallFlow::take_deletes() {
	std::vector<int64_t> out;
	out.swap(deletes_);
	return out;
}

void InstallFlow::send_stream(const dl::Item &item, dl::ActionKind kind, const std::string &text) {
	ToastQueue &toasts = toasts_;
	router_.submit(dl::request_for(item, kind, text), [this, &toasts](const ActionResult &r) {
		if (r.reply.ok)
			accepted_ = true;
		else
			toasts.push(failure_text(r.reply), ToastKind::Error, 6.0f);
	});
}

bool InstallFlow::run_stream(const dl::Item &item, const dl::Action &action) {
	if (!may_ask())
		return false;
	if (!action.confirm) {
		send_stream(item, action.kind);
		return false;
	}
	stream_ = item;
	stream_action_ = action.kind;
	prompt_ = Prompt();
	prompt_.open = true;
	prompt_.heading = action.heading;
	prompt_.body = action.body;
	prompt_.yes = action.yes;
	prompt_.no = action.no;
	prompt_.no_first = true;
	prompt_.about_all = true;
	prompt_.danger = action.danger;
	prompt_.subject = item.title;
	pending_ = Ask::Stream;
	focus_.opened(prompt_.no_first);
	return true;
}

bool InstallFlow::ask_clear_installed(const std::vector<std::string> &paths, int streams) {
	if (!may_ask())
		return false;
	const int count = static_cast<int>(paths.size()) + streams;
	if (count == 0) {
		toasts_.push("Nothing on the list is installed.", ToastKind::Info, 4.0f);
		return false;
	}
	clear_paths_ = paths;
	clear_streams_ = streams;
	prompt_ = Prompt();
	prompt_.open = true;
	prompt_.heading = "Clear installed from the list?";
	prompt_.body = (count == 1 ? std::string("One installed item leaves this list.") : std::to_string(count) + " installed items leave this list.") +
	               (!paths.empty() ? " Nothing is deleted: the downloaded files stay on the console." : count == 1 ? " The game stays installed." : " The games stay installed.");
	prompt_.yes = "Clear";
	prompt_.no = "Keep them";
	prompt_.no_first = true;
	prompt_.about_all = true;
	pending_ = Ask::ClearInstalled;
	focus_.opened(prompt_.no_first);
	return true;
}

bool InstallFlow::ask_cancel_all(int count) {
	if (!may_ask())
		return false;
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
	focus_.opened(prompt_.no_first);
	return true;
}

bool InstallFlow::ask_dismiss(const Item &item) {
	if (!may_ask())
		return false;
	for (const Tidy &t : tidy_for(item))
		if (t.kind == TidyKind::RemoveFromList && !t.enabled) {
			toasts_.push(t.reason, ToastKind::Info, 5.0f);
			return false;
		}
	path_ = item.path;
	prompt_ = Prompt();
	prompt_.open = true;
	prompt_.heading = "Take it off this list?";
	prompt_.body = "Only the entry goes. The downloaded files stay on the console and are not deleted.";
	prompt_.yes = "Take it off the list";
	prompt_.no = "Keep it";
	prompt_.no_first = true;
	pending_ = Ask::Dismiss;
	focus_.opened(prompt_.no_first);
	return true;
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
