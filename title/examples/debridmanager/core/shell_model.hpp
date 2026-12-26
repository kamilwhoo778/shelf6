// The shell's logic that needs no GPU: the sections and how they cycle, what the back button does, the
// plain-language texts of the status strip and the startup screen, the aggregate download progress, the
// toast queue and the smoothing the light follows. The screens draw from these; title/tests/ tests them.
#pragma once

#include "worker.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace dm {

// ---------- sections ----------

// The rail, top to bottom. The providers come first so a signed-in service is one press away.
enum class SectionId : int { TorBox, RealDebrid, Premiumize, AllDebrid, Downloads, Install, Settings };
inline constexpr int kSectionCount = 7;

const char *section_label(SectionId id);
// The service's id for a provider section ("torbox", "realdebrid", "premiumize", "alldebrid"), nullptr for the others
const char *provider_id(SectionId id);
inline bool is_provider(SectionId id) { return provider_id(id) != nullptr; }
// Moving the rail highlight with up/down: stops at the ends instead of wrapping
SectionId step_section(SectionId current, int delta);

// ---------- tabs ----------

// debrid-manager: L1 and R1 belong to tabbed views, never to the left menu (up/down on it moves between sections). A section with tabs
// (Settings: Accounts, Downloads, Display, Service and updates, About) reports them; the shell steps through them.
struct Tabs {
	int count = 0;                    // 0: the section has no tabs (the default of every section)
	int index = 0;                    // the one shown
	const char *hint = "Switch page"; // what the hint bar says for L1/R1
};
// Where L1 (delta -1) or R1 (+1) goes: the tab before or after `tabs.index`, wrapping at both ends; -1 when nothing happens: the
// section has no tabs (or one), or a dialog or the sign-in card is open
int tab_after(const Tabs &tabs, int delta, bool dialog_open);
// The words for the L1/R1 hint, nullptr when the buttons do nothing now (so no hint)
const char *tab_hint(const Tabs &tabs, bool dialog_open);

// ---------- back ----------

enum class Zone { Rail, Content };
enum class BackAction {
	None,         // nothing to go back to (the rail on its own)
	CloseMenu,    // the OPTIONS menu is open
	CloseDialog,  // a dialog or the details panel of a section is open
	SectionBack,  // the section is inside a page: it pops one level
	FocusRail,    // the section is at its first page: focus returns to the rail
};

struct BackState {
	bool menu_open = false;
	bool dialog_open = false;
	Zone zone = Zone::Rail;
	int section_depth = 0; // how many pages deep the focused section is (0 = its first page)
};
BackAction next_back(const BackState &state);

// ---------- text ----------

// "1.4 GB", "812 MB", "37 KB", "0 B": binary units, one decimal below 100, none from 100 up
std::string format_bytes(int64_t bytes);
// "12.4 MB/s"; "0 B/s" when idle
std::string format_speed(int64_t bytes_per_second);
// "412 GB free"; empty when the free space is not known
std::string format_free(int64_t free_bytes);
// "2h 5m", "7m 20s", "45s"; empty when there is nothing sensible to show
std::string format_eta(int64_t seconds);

enum class Tone { Neutral, Good, Busy, Warning, Bad };

struct StripText {
	std::string service;       // "Connected", "Starting the service", "Not running"
	Tone service_tone = Tone::Neutral;
	std::string space;         // "412 GB free", "179 GB free after downloads", "USB 0: 179 GB free", empty when unknown
	std::string space_compact; // the same with "after queue": for a strip with no room for the longer words
	std::string transfers;     // "2 active, 48.3 MB/s", "No active transfers"
	bool transfers_active = false;
	std::string warning;       // a failed replacement: the older service stays; empty otherwise
};
// debrid-manager: Task 10b. What the console's installer is doing, from the Install section's own count (inst::activity_of), so the
// status strip and the section's header never disagree: `running` installing (or starting), `waiting` in the queue
struct InstallActivity {
	int running = 0;
	int waiting = 0;
	bool any() const { return running > 0 || waiting > 0; }
};
// "Installing 2  ·  1 waiting", "3 waiting", "Installing 1": the strip's words for it (empty when nothing installs)
std::string install_activity_text(const InstallActivity &activity);
StripText strip_text(const Snapshot &snapshot, const InstallActivity &installs = InstallActivity());

// The startup screen, from the supervisor's state
struct StartupText {
	std::string headline;   // large: what is happening
	std::string detail;     // smaller: why, or what to do
	bool failed = false;    // the error card and "Try again" show
	// debrid-manager: loader help. No payload loader is not an alarm: the message alone, in the normal text colour, with no headline (and
	// no warning icon); the screen carries on by itself. Every other failure keeps its headline and its colour.
	bool calm = false;
	bool done = false;      // connected: the shell may take over
};
StartupText startup_text(const DaemonStatus &status);

// debrid-manager: loader help. The buttons of the failed startup screen, in order; the first is the primary one. With no payload loader
// (status.no_loader) the screen stays short: "Getting started" (Cross) opens the page that explains what to start, and "Try again" moves to
// Square. Any other failure keeps its one button, Try again on Cross.
enum class StartupAction { None, TryAgain, GettingStarted };
enum class StartupPad { Cross, Square };
struct StartupButton {
	StartupAction action = StartupAction::None;
	StartupPad pad = StartupPad::Cross;
	const char *label = "";
};
std::vector<StartupButton> startup_buttons(const DaemonStatus &status);

// The Getting started page: what to run so that a payload loader answers on port 9021. Plain lines for kit/text_viewer.cpp's guide
// markup ("1. " a numbered step, "> " the alternative, set apart). The words are the user's.
const char *getting_started_title();
std::vector<std::string> getting_started_lines();

// What the pad does on the startup screen (GPU-free so it is host-tested; kit/app.cpp acts on the event). The page closes with Circle, and
// by itself once the screen is no longer the "no payload loader" one: the service answered, or a loader took the file and it carries on.
class StartupScreen {
public:
	enum class Event {
		None,
		Retry,        // Try again was chosen
		OpenGuide,    // Getting started was chosen
		CloseGuide,   // Circle closed the page
		GuideEnded,   // the page closes by itself: the screen moved on
	};
	Event update(const DaemonStatus &status, bool cross, bool square, bool circle);
	bool guide_open() const { return guide_open_; }

private:
	bool guide_open_ = false;
};

// ---------- downloads ----------

struct Progress {
	int active = 0;          // what is going on now: queued and waiting ones are not
	double fraction = 0.0;   // done / total over the active ones with a known size, 0..1
	bool known = false;      // some active one has a size
};
// The ring and the number at Downloads: the jobs
Progress downloads_progress(const Snapshot &snapshot);
// ... and at Install: the Stream Installs, and the downloaded packages the console is installing (`installs`; how far those are is not in it)
Progress installs_progress(const Snapshot &snapshot, const InstallActivity &installs);

// ---------- providers ----------

// Is a provider signed in, according to GET status? (false before the first answer)
bool provider_signed_in(const Snapshot &snapshot, SectionId id);
// The service no longer accepts the stored sign-in (GET status: "refused"): it stays in the list and asks to sign in again
bool provider_refused(const Snapshot &snapshot, SectionId id);
bool any_provider_signed_in(const Snapshot &snapshot);

// ---------- toasts ----------

enum class ToastKind { Info, Success, Warning, Error };

struct Toast {
	uint64_t id = 0;
	std::string text;
	ToastKind kind = ToastKind::Info;
	float age = 0.0f;       // seconds since it appeared
	float lifetime = 4.0f;  // seconds on screen
};

// At most kMax at a time; a newer one pushes the oldest out. Time moves only through update(), so tests
// and the fixed-step preview are exact.
class ToastQueue {
public:
	static constexpr int kMax = 3;
	static constexpr float kSlideIn = 0.35f;   // seconds to slide in
	static constexpr float kSlideOut = 0.30f;  // seconds to slide out at the end of its life

	uint64_t push(std::string text, ToastKind kind = ToastKind::Info, float lifetime = 4.0f);
	void update(float dt);
	void dismiss_all();
	const std::vector<Toast> &items() const { return items_; }
	bool empty() const { return items_.empty(); }
	// 0 just before it appears, 1 fully in; falls back to 0 as it leaves
	static float presence(const Toast &toast);

private:
	std::vector<Toast> items_;
	uint64_t next_id_ = 1;
};

// ---------- smoothing ----------

// Moves value toward target with a time constant (seconds): after tau it has covered 63% of the distance.
// Exact for any dt, so the result does not depend on the frame rate.
float ease_toward(float value, float target, float dt, float tau);

} // namespace dm
