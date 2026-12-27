// The title's own update (debrid-manager: Task 9), behind a named interface. Settings > Service and updates shows the title's
// version, whether a newer one is out, and an "Update now" that has the service do the work: GET/POST title/update. The
// service downloads PPSA83626.zip, checks and unpacks it, and swaps the folders once this title has closed (it sees that
// because every request this title sends carries the title header, and the requests stop when it closes). This file holds
// the state machine and the words; it never blocks and never touches the GPU.
//
//   Idle -> Checking -> UpToDate | Available | Blocked | Failed
//   Available -> (Update now) -> Downloading -> Verifying -> Unpacking -> WaitingForClose -> Installing -> Finishing -> Done
//   any step -> Failed (the service's reason, in its words)
//
// WaitingForClose is the prompt "Close Debrid Manager to finish the update": the title closes the normal way (the OPTIONS
// menu's Close) and the service installs the new version a few seconds later, then opens it again.
#pragma once

#include "results.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace dm {

enum class TitleUpdatePhase {
	Unavailable,      // this build cannot update the title (the placeholder)
	Idle,             // nothing asked yet
	Checking,
	UpToDate,
	Available,        // a newer title is out and can be installed: `latest`
	Blocked,          // a newer title is out but cannot be installed from here (the release has no package or no checksum)
	Downloading,
	Verifying,
	Unpacking,
	WaitingForClose,  // everything is ready: the title must close
	Installing,
	Finishing,        // the new title is in place: the service scans again and opens it
	Done,
	Failed,           // `error` says why
};

// How the line under the headline is coloured
enum class UpdateTone { Normal, Good, Warning, Bad };

struct TitleUpdateState {
	TitleUpdatePhase phase = TitleUpdatePhase::Unavailable;
	std::string installed;   // "2.0.0" ("" when not known)
	std::string latest;      // the newer version, when there is one
	std::string headline;    // the card's title: "Debrid Manager 2.1.0 is available"
	std::string text;        // the card's second line, plain language
	std::string pill;        // the button's words
	bool pill_enabled = false;
	UpdateTone tone = UpdateTone::Normal;
	bool installable = false; // Update now (or Try again) would start a job
	float progress = -1.0f;  // 0..1 while a step has a size, -1 when it has none
	int64_t done = 0;
	int64_t total = 0;

	bool busy() const {
		switch (phase) {
		case TitleUpdatePhase::Checking:
		case TitleUpdatePhase::Downloading:
		case TitleUpdatePhase::Verifying:
		case TitleUpdatePhase::Unpacking:
		case TitleUpdatePhase::WaitingForClose:
		case TitleUpdatePhase::Installing:
		case TitleUpdatePhase::Finishing: return true;
		default: return false;
		}
	}
	bool can_check() const {
		return phase == TitleUpdatePhase::Idle || phase == TitleUpdatePhase::UpToDate || phase == TitleUpdatePhase::Available ||
		       phase == TitleUpdatePhase::Blocked || phase == TitleUpdatePhase::Failed || phase == TitleUpdatePhase::Done;
	}
	// Update now: a newer title is out that can be installed (also after a failed try)
	bool can_install() const { return installable; }
	// The prompt that asks the title to close
	bool close_prompt() const { return phase == TitleUpdatePhase::WaitingForClose; }
};

// Who wants to know. Asked: the "Check now" button, so the answer is announced. AtStart: the app itself, when it opens; only the
// card changes, and the question at the start (core/update_prompt.hpp) reads it.
enum class CheckKind { Asked, AtStart };

class TitleUpdater {
public:
	virtual ~TitleUpdater() = default;
	virtual TitleUpdateState state() const = 0;
	// Ask GitLab, through the service, whether a newer title is out. Does nothing while busy.
	virtual void check(CheckKind kind = CheckKind::Asked) = 0;
	// Update now. Does nothing when !state().can_install().
	virtual void install() = 0;
	// Once a frame
	virtual void update(double dt) {}
	// A toast-sized sentence for the last finished step, once ("" when none)
	virtual std::string take_announcement() { return std::string(); }
};

// What GET title/update answers (src/titleupdate.c: titleupdate_json)
struct TitleUpdateInfo {
	bool ok = false;
	std::string installed;   // "2.0.0", "" when no title is installed
	std::string latest;      // "2.1.0"
	std::string tag;
	bool newer = false;
	bool asset = false;
	bool checksum = false;
	bool available = false;
	int64_t size = 0;
	std::string check_error;
	bool running = false;
	std::string phase;       // idle downloading verifying staging waiting_for_title_exit installing rescanning done failed
	int64_t done = 0;
	int64_t total = 0;
	std::string error;
	std::string warning;
	std::string version;     // the content version the running job installs
};
TitleUpdateInfo parse_title_update(const json::Value &doc);

// The real updater: talks to the service through the router (async: submit, and the handler runs from pump() on the UI thread)
class ServiceTitleUpdater final : public TitleUpdater {
public:
	// `title_version` is this title's own version (kAppVersion)
	ServiceTitleUpdater(ResultRouter &router, std::string title_version) : router_(router), title_version_(std::move(title_version)) {}

	TitleUpdateState state() const override { return state_; }
	void check(CheckKind kind = CheckKind::Asked) override;
	void install() override;
	void update(double dt) override;
	std::string take_announcement() override;

private:
	void adopt(const TitleUpdateInfo &info);
	void poll();
	void fail(const std::string &text);
	void describe();

	ResultRouter &router_;
	std::string title_version_;
	TitleUpdateState state_;
	TitleUpdateInfo info_;
	bool started_here_ = false;    // this run pressed Update now (a finished job from earlier is not "Done" now)
	bool polling_ = false;         // a progress request is out
	uint64_t epoch_ = 0;
	double since_poll_ = 0.0;
	int misses_ = 0;               // progress polls in a row the service did not answer
	std::string announcement_;
	std::string last_error_;
};

// What the title has when there is no service to ask: no update path, and it says so
class PlaceholderTitleUpdater final : public TitleUpdater {
public:
	TitleUpdateState state() const override {
		TitleUpdateState s;
		s.phase = TitleUpdatePhase::Unavailable;
		s.headline = "Debrid Manager title";
		s.text = "Updating the title from here is not available.";
		s.pill = "Not available";
		return s;
	}
	void check(CheckKind = CheckKind::Asked) override {}
	void install() override {}
};

// "12.4 MB of 30.2 MB" for a step with a size
std::string format_progress(int64_t done, int64_t total);

} // namespace dm
