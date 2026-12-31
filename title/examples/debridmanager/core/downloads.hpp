// The Downloads screen's model, with no GPU and no kit: the service's jobs (GET jobs) and Stream Installs
// (GET streams) as one list of items, in the order, with the words, and offering the actions of the 1.x web UI
// (its job model, buttons, queue filter and list order).
// The screen (kit/downloads_section.cpp) draws from this; title/tests/test_downloads.cpp tests it.
#pragma once

#include "client.hpp"
#include "shell_model.hpp"
#include "worker.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace dm::dl {

// What a progress filament looks like: one treatment per kind of state
enum class Look {
	Active,         // moving: amber filament, bloom, bright head, a shimmer at a speed tied to the rate
	Waiting,        // queued, starting, waiting for archive parts: dashes on the track, one slow pulse
	Paused,         // paused, cancelled, stopped: a dull filament, no glow, no shimmer
	Failed,         // failed, needs a password, needs storage: danger colour, how far it got, a break
	Done,           // complete: success colour, settles into a solid line
	Indeterminate,  // unpacking or moving with no size: a short filament sweeping back and forth
};

enum class Phase { Queued, Starting, Running, Unpacking, Moving, Done, Paused, Failed, Cancelled, Stopped, Installed };

// One row of the list: a download job, or a Stream Install
struct Item {
	std::string key;        // "job:12" or "install:ab12cd34": what a sparkline and a toast are keyed by
	bool image_install = false, image_saved = false;
	bool install = false;
	int id = 0;             // jobs: the id the job routes take
	std::string sid;        // stream installs: the id stream/remove takes
	std::string name;
	std::string title;      // stream installs: the game's name, else the file's without its extension
	std::string what;       // stream installs: "Patch  Â·  3.7 GB"
	bool local = false;     // stream installs: a downloaded package, which the Install screen has from GET installs already
	std::string raw;        // the service's own state word
	Phase phase = Phase::Queued;
	Look look = Look::Waiting;
	std::string label;      // "Downloading", "Needs password", ...
	Tone tone = Tone::Busy; // the label's colour: Good (complete), Bad (failed), Busy
	std::string source;     // "TorBox", "Real-Debrid", "Premiumize", "Direct link", "Stream Install"
	int64_t total = 0, done = 0;
	double percent = 0.0;   // 0..100
	int64_t speed = 0;      // bytes per second
	int64_t eta = -1;       // seconds, -1 when not known
	std::string metrics;    // "2.4 GB / 7.8 GB", "Size unavailable"
	std::string pace;       // "36.7 MB/s · 2m 10s left"
	std::string note;       // the error or note text under the bar
	std::string path;       // where the file goes
	std::string folder;     // the download folder it is in (jobs): where the same folder on another drive is worked out from
	int64_t need = 0;       // jobs stopped for space: what putting it on another drive takes (the service counts it)
	int64_t largest = 0;    // ... and the biggest file it holds (an archive's biggest file may be more than it weighs: FAT32 stops at 4 GiB)
	std::string details;    // connections and so on, for the side panel
	std::string connections; // an install that is running: "3 of 16 connections · 920 MB ready"
	std::string waits;       // ... and "waiting for the PS5" or "waiting for the download", once measured
	bool needpass = false, nospace = false, waiting_parts = false, complete = false;
	bool post = false;      // unpacking or moving
	bool busy = false;      // queued, starting, downloading, unpacking or moving (web BUSY)
	bool active = false;    // job_is_active / install_is_active: what "active" means everywhere (never queued)
	bool running = false;   // downloading, or installing: the states that have a speed and an ETA
	bool failed = false;    // "failed" (jobs) or "failed" (installs)
	bool attention = false; // failed, or an install that waits for the player or that the console did not confirm
	std::vector<std::string> questions;   // an install that needs an answer: what to say yes to
	bool deleting = false;  // its downloaded files are being deleted (the user asked; the service does it): nothing else can be done with it
	bool indeterminate = false;

	bool has_total() const { return total > 0; }
	double fraction() const { return total > 0 ? std::min(1.0, static_cast<double>(done) / static_cast<double>(total)) : 0.0; }
};

// The items of a snapshot: its jobs, then its Stream Installs (an entry of GET streams that has an install state),
// in the service's order
std::vector<Item> items_of(const Snapshot &snapshot);
// ... those of the Downloads screen: what is saved as a file
std::vector<Item> downloads_of(const std::vector<Item> &items);
// ... those of the Install screen, in its order: what runs, what waits for the player, what comes next, what went wrong, what is installed
std::vector<Item> installs_of(const std::vector<Item> &items);
Item job_item(const json::Value &job);
Item install_item(const json::Value &stream);

// What the side panel says about an item that is not transferring (no speed, nothing to plot): where it stands, why,
// and what to do about it, in plain words
struct Explanation {
	std::string heading;  // "Paused", "Download failed", "Password needed"
	std::string summary;  // "Paused at 21.8 GB of 62.0 GB"
	std::string detail;   // the error or the service's note, as it came
	std::string hint;     // what happens next, or what to do
};
Explanation explain(const Item &item);

// The order of the list: running ones first (installs, then jobs), then the rest of the jobs, then the other
// installs, then the paused ones (the 1.x web UI's download order)
std::vector<Item> ordered(const std::vector<Item> &items);

enum class Filter { All, Active, Attention };
bool matches(const Item &item, Filter filter);

// What the header says, from every item (a filter does not change it)
struct Counts {
	int running = 0;     // the active ones (see job_is_active); the header's strip and the badges count the same
	int queued = 0;
	int attention = 0;   // failed jobs, and installs that failed or need the player
	int finished = 0;    // done and complete, or installed: what Clear finished removes
	int total = 0;
	int64_t speed = 0;   // bytes per second over the downloading jobs and installs that report one (as the strip)
};
Counts counts_of(const std::vector<Item> &items);

// ---------- actions (web jobButtons) ----------

enum class ActionKind {
	Password,  // Enter password
	Move,      // Choose another folder (needs the folder picker, Task 8); a job stopped for space: Choose another drive
	QueueTop, QueueUp, QueueDown,
	Pause,
	Resume,    // Resume, or Retry when the job failed
	Cancel,    // asks first
	Remove,    // Remove from list: saved files stay
	Stop,      // a running Stream Install: asks first
	Answer,    // an install that needs an answer: both buttons of its question are one (request_for's text: "1" install, "0" do not)
	Install,   // a finished download with something the console can install: opens the Install section on it (nothing is sent)
	DeleteFiles, // Delete downloaded files: asks first (what it would take, and whether the game stays); the service deletes in the background through its safe remover
};

struct Action {
	ActionKind kind = ActionKind::Remove;
	std::string label;
	bool primary = false;   // the one ✕ does on the card itself
	bool danger = false;
	bool confirm = false;   // a dialog first, with the web page's own words
	// the dialog, when confirm is set
	std::string heading, body, yes, no;
};

// The actions an item offers, in the web page's order. The Move action is left out unless `folder_picker` is true:
// it needs Task 8's folder browser, and a button that does nothing is worse than none.
// `installable`: the service lists something in this finished job that can be installed now (the Install section's
// InstallsMonitor::job_installable); the Install action then comes first and is the one ✕ does.
std::vector<Action> actions_for(const Item &item, bool folder_picker, bool installable = false);
// A job whose files can be deleted: finished, failed or paused, and not being worked on (a Stream Install has no files of its own).
// The service has the last word (it also refuses while another download into the same folder is running).
bool can_delete_files(const Item &item);
// The action ✕ does on the card: Install, else Enter password, else Choose another drive (a job stopped for space), else
// Resume/Retry, else Pause, else Answer, else Remove, else Stop; none when empty
const Action *primary_action(const std::vector<Action> &actions);

// The request an action sends (the routes and parameters the 1.x web UI used): jobs/pause|resume|cancel|remove with the
// id, stream/remove with the stream id (force=1 while it runs), jobs/password and jobs/move.
// `text`: the password, the folder, or (Delete downloaded files) the token of the question the user said yes to
Request request_for(const Item &item, ActionKind kind, const std::string &text = std::string());
// Delete downloaded files asks the service first what deleting this job's files would take (the files, the bytes, the downloads that
// share its folder): the question names that, and request_for(DeleteFiles, token) asks for exactly that
Request delete_preview_request(const Item &item);
// Clear finished: jobs/clear with id 0, as the web page sends it
Request clear_request();

// ---------- the filament's rate ----------

// 0..1 from a speed in bytes per second, on a log scale (100 KB/s ~ 0, 150 MB/s ~ 1)
float rate_class(int64_t bytes_per_second);
// How fast the shimmer travels along the filament, in pixels per second: 0 when nothing moves, 36 at a trickle,
// 400 at full speed
float shimmer_speed(int64_t bytes_per_second);

// A "nice" top for a speed chart: the smallest of 1, 1.5, 2, 3, 5, 7.5 times a power of ten that is at least
// `value`, and at least 1,000,000 (1 MB/s)
double chart_ceiling(double value);

} // namespace dm::dl
