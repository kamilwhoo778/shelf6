// The service's own update, as the web page did it (checkUpdate, installUpdate): GET update[?fresh=1] asks for the newest
// release, POST update downloads and installs it (the service then restarts). Without the GPU.
#pragma once

#include "results.hpp"

#include <string>

namespace dm {

// What GET update answers (src/update.c: update_json)
struct UpdateInfo {
	bool ok = false;
	std::string current;
	std::string latest;
	bool newer = false;
	std::string name;
	std::string published;
	std::string error;
	int64_t checked_ago_s = -1;
};
UpdateInfo parse_update(const json::Value &doc);

enum class UpdatePhase {
	Idle,         // not asked yet
	Checking,
	UpToDate,
	Available,    // `info.latest` is newer
	CheckFailed,  // the check could not finish: `text`
	Installing,   // POST update is running (it downloads, then the service restarts)
	Restarting,   // the service accepted: it comes back as `version`
	InstallFailed,
};

struct UpdateView {
	UpdatePhase phase = UpdatePhase::Idle;
	UpdateInfo info;
	std::string text;      // the line the row shows, plain language
	std::string version;   // Restarting: the version the service is starting
};

class ServiceUpdate {
public:
	explicit ServiceUpdate(ResultRouter &router) : router_(router) {}

	const UpdateView &view() const { return view_; }
	bool busy() const { return view_.phase == UpdatePhase::Checking || view_.phase == UpdatePhase::Installing; }
	bool can_install() const { return view_.phase == UpdatePhase::Available; }

	// GET update; fresh asks GitHub again (the Check for updates button), otherwise the service's cached answer
	void check(bool fresh);
	// POST update. Only when a newer release is known.
	void install();
	// Once a frame, with the version the service reports now: a restart that brings the new version ends in UpToDate
	void observe(const std::string &service_version);
	// A toast-sized sentence for the last finished step, once ("Update available: v2.1.0", "Up to date (2.0.0)")
	std::string take_announcement();

private:
	ResultRouter &router_;
	UpdateView view_;
	uint64_t epoch_ = 0;
	std::string announcement_;
};

} // namespace dm
