// The title's own update, behind a named interface. Settings > Service and updates > "Debrid Manager title" shows the title's
// version and offers a check and an install; what they do is the title updater's business, which Task 9 implements
// (the service downloads PPSA97630.zip, verifies and stages it, and installs it while the title is closed). Until then
// the placeholder says the update is not available and does nothing, so no button is a lie.
#pragma once

#include <string>

namespace dm {

enum class TitleUpdatePhase {
	Unavailable,   // this build cannot update the title yet
	Idle,          // nothing checked
	Checking,
	UpToDate,
	Available,     // a newer title is out: `latest`
	Installing,
	Failed,        // `text` says why
};

struct TitleUpdateState {
	TitleUpdatePhase phase = TitleUpdatePhase::Unavailable;
	std::string latest;   // the newer version, when there is one
	std::string text;     // one line for the row, plain language
	bool can_check() const { return phase == TitleUpdatePhase::Idle || phase == TitleUpdatePhase::UpToDate || phase == TitleUpdatePhase::Failed ||
	                                 phase == TitleUpdatePhase::Available; }
	bool can_install() const { return phase == TitleUpdatePhase::Available; }
};

class TitleUpdater {
public:
	virtual ~TitleUpdater() = default;
	virtual TitleUpdateState state() const = 0;
	// Ask whether a newer title is out. Does nothing when !state().can_check().
	virtual void check() = 0;
	// Install the newer title. Does nothing when !state().can_install().
	virtual void install() = 0;
	// Once a frame
	virtual void update(double dt) {}
};

// What the title has until Task 9: no update path, and it says so
class PlaceholderTitleUpdater final : public TitleUpdater {
public:
	TitleUpdateState state() const override {
		TitleUpdateState s;
		s.phase = TitleUpdatePhase::Unavailable;
		s.text = "Updating the title from here is not available yet.";
		return s;
	}
	void check() override {}
	void install() override {}
};

} // namespace dm
