#include "service_update.hpp"

#include "daemon.hpp"

namespace dm {

namespace {
std::string without_v(const std::string &v) { return !v.empty() && (v[0] == 'v' || v[0] == 'V') ? v.substr(1) : v; }
} // namespace

UpdateInfo parse_update(const json::Value &doc) {
	UpdateInfo u;
	if (!doc.is_object())
		return u;
	u.ok = true;
	u.current = doc.str("current");
	u.latest = doc.str("latest");
	u.newer = doc.flag("newer");
	u.name = doc.str("name");
	u.published = doc.str("published");
	u.error = doc.str("error");
	u.checked_ago_s = doc.has("checked_ago_s") ? doc.integer("checked_ago_s", -1) : -1;
	return u;
}

void ServiceUpdate::check(bool fresh) {
	if (busy())
		return;
	const uint64_t epoch = ++epoch_;
	view_.phase = UpdatePhase::Checking;
	view_.text = "Checking for updates...";
	router_.submit(api::update_check(fresh), [this, epoch, fresh](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		if (!r.reply.ok) {
			view_.phase = UpdatePhase::CheckFailed;
			view_.text = "Could not check: " + (r.reply.unreachable ? std::string("the service did not answer") : r.reply.error);
			if (fresh)
				announcement_ = view_.text;
			return;
		}
		view_.info = parse_update(r.reply.json);
		if (view_.info.newer) {
			view_.phase = UpdatePhase::Available;
			view_.text = "Update available: " + view_.info.latest;
			if (fresh) // the quiet check on entering the page only updates the row
				announcement_ = view_.text;
		} else if (!view_.info.error.empty()) {
			// GitHub could not be asked (no release yet, a rate limit, no network)
			view_.phase = UpdatePhase::CheckFailed;
			view_.text = "Could not check: " + view_.info.error;
			if (fresh)
				announcement_ = "Update check: " + view_.info.error;
		} else {
			view_.phase = UpdatePhase::UpToDate;
			view_.text = "Up to date (" + view_.info.current + ")";
			if (fresh)
				announcement_ = view_.text;
		}
	});
}

void ServiceUpdate::install() {
	if (!can_install())
		return;
	const uint64_t epoch = ++epoch_;
	view_.phase = UpdatePhase::Installing;
	view_.text = "Downloading " + view_.info.latest + "...";
	router_.submit(api::update_install(), [this, epoch](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		if (!r.reply.ok) {
			view_.phase = UpdatePhase::InstallFailed;
			view_.text = "Update failed: " + (r.reply.unreachable ? std::string("the service did not answer") : r.reply.error);
			announcement_ = view_.text;
			return;
		}
		view_.phase = UpdatePhase::Restarting;
		router_.source().service_restarting();   // the gap while the new copy takes over is not a service that went away
		view_.version = r.reply.json.str("version", view_.info.latest);
		view_.text = "Starting " + view_.version + "...";
		announcement_ = "The service is restarting as " + view_.version + ".";
	});
}

void ServiceUpdate::observe(const std::string &service_version) {
	if (view_.phase != UpdatePhase::Restarting || service_version.empty())
		return;
	if (compare_versions(without_v(service_version), without_v(view_.version)) >= 0) {
		view_.phase = UpdatePhase::UpToDate;
		view_.info.current = service_version;
		view_.info.newer = false;
		view_.text = "Updated to " + service_version;
		announcement_ = view_.text;
	}
}

std::string ServiceUpdate::take_announcement() {
	std::string s;
	s.swap(announcement_);
	return s;
}

} // namespace dm
