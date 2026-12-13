// The Install section's model, with no GPU and no kit: what the service lists as installable (GET installs), the drives
// an install can go to (GET installs/destinations), the words the screen shows for each state, what a button does, and
// how the service's refusals (a guard that wants a confirmation, a patch without its base) become a question or a toast.
// The screen (kit/install_section.cpp) draws from this; title/tests/test_installs.cpp tests it.
//
// The contract is the service's (src/smp.c, docs/TECHNICAL.md "Installs"): the title only reads those answers.
#pragma once

#include "client.hpp"
#include "results.hpp"
#include "shell_model.hpp"
#include "worker.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dm::inst {

enum class Source { Pkg, Folder, Image };
enum class Kind { Base, Patch, Dlc, Unknown };
enum class State { Ready, Starting, Queued, Installing, Installed, Failed };
enum class Cleanup { Off, Pending, Deleted, Kept };

// One installable thing in a finished download: a package, a game folder or an image
struct Item {
	std::string path;          // what every request names it by
	std::string name;          // the file or folder name
	int job_id = 0;            // the finished download it came from
	Source source = Source::Pkg;
	std::string title_id;
	std::string title_name;
	std::string content_id;
	Kind kind = Kind::Unknown;
	std::string version;
	int64_t size = 0;
	bool has_icon = false;
	std::string icon_revision;
	State state = State::Ready;
	std::string error;         // a plain sentence once the state is Failed
	std::string note;          // a short remark ("Cancelled.")
	int64_t done = 0, total = 0;   // the install's own progress, when the service has it
	std::string destination;
	bool already_installed = false;
	bool newer_installed = false;
	std::string installed_version;
	bool base_missing = false;
	std::string base_path;
	std::string warning;
	bool can_install = true;   // false: ShadowMountPlus cannot install this kind of source
	std::string via;           // "shadowmountplus" or "shsrv"
	Cleanup cleanup = Cleanup::Off;
	bool deleted_after_install = false;
	bool confirmed = false;
	std::string kept_reason;

	// the files were removed after the install: it can not be installed again (the service answers 409 removed)
	bool removed() const { return deleted_after_install || cleanup == Cleanup::Deleted; }
	bool busy() const { return state == State::Starting || state == State::Queued || state == State::Installing; }
	bool folder_or_image() const { return source != Source::Pkg; }
};

struct Smp {
	bool known = false;
	bool available = false;
	std::string version;
	bool pkg_install = false;
	bool install_game_source = false;
	std::string error;
	std::string message;       // a sentence from the service when something is missing
};

struct Settings {
	bool auto_install = false;
	bool delete_after_install = false;
	std::string install_destination;
};

struct QueueEntry {
	std::string path, title_id, title_name, version;
	Kind kind = Kind::Unknown;
	int64_t size = 0;
};

struct Queue {
	bool known = false;        // null until the service has asked ShadowMountPlus once
	bool running = false;
	int completed = 0, total = 0;
	std::vector<QueueEntry> entries;
};

struct Current {
	bool known = false;
	bool active = false;
	bool cancellable = false;
	std::string state, operation, title_id, title_name, source, destination, error;
	int64_t total_bytes = 0, processed_bytes = 0;
	int percent = -1;          // 0..100, -1 when not known
	int64_t speed = 0;
};

struct Installs {
	bool known = false;        // an answer has been read
	int64_t revision = 0;
	Smp smp;
	Settings settings;
	std::vector<Item> items;   // the service's order
	int installing = 0;
	Queue queue;
	Current current;
};

Installs parse_installs(const json::Value &doc);
Item parse_item(const json::Value &json);

// ---------- words ----------

// The title shown for an item: its game title, else the file name without its extension
std::string title_of(const Item &item);
// "Base game", "Patch", "DLC", "Package", "Game folder", "Image"
std::string kind_label(const Item &item);
// "Base game  ·  01.000.000  ·  12.4 GB": what it is, its version and its size (parts that are not known are left out)
std::string meta_line(const Item &item);

struct Words {
	std::string chip;          // short, on the card: "Ready", "Installing 40%", "Installed"
	Tone tone = Tone::Neutral; // Good: success, Busy and Warning: amber, Bad: danger, Neutral: quiet
	std::string detail;        // a sentence for the details panel and the card's second line
	std::string hint;          // what to do about it, when there is something (empty otherwise)
};
// `fraction` is how far an install that is running has got, 0..1, or negative when it is not known
Words words_of(const Item &item, double fraction);
// How far an install is, 0..1, or -1: from the item's own progress, else from the service's current job when it is this one
double fraction_of(const Installs &installs, const Item &item);

// What the one big button of an item does
enum class ActionKind { None, Install, AddToLibrary, InstallAgain, AddAgain, Retry, Cancel };
struct Action {
	ActionKind kind = ActionKind::None;
	std::string label;
	bool enabled = true;
	std::string reason;        // why it does nothing, when it is not enabled (or the item has no action)
	bool needs_destination() const { return kind == ActionKind::AddToLibrary || kind == ActionKind::AddAgain; }
};
Action action_for(const Item &item);

// The list in the order of the screen: what is installing, then what is waiting, then what is ready, then failures, then
// what is installed, then what was cleaned up (the service's order inside each group)
std::vector<Item> ordered(const std::vector<Item> &items);

struct Counts {
	int ready = 0;             // can be installed now: ready, installable, not installed already, and its base game is there
	int needs_base = 0;        // a patch or DLC whose base game is not installed (it is not counted as ready)
	int running = 0;           // installing or starting
	int waiting = 0;           // in the install queue
	int busy = 0;              // running + waiting
	int failed = 0;
	int installed = 0;
	int total = 0;
};
Counts counts_of(const std::vector<Item> &items);
// "2 ready to install  ·  1 installing", "Nothing to install"
std::string status_line(const Counts &counts);
// The same running and waiting numbers for the status strip (shell_model.hpp), so the strip and the header never disagree
InstallActivity activity_of(const Counts &counts);

// ---------- what the title keeps ----------

// The latest answer of GET installs, parsed once per answer (the shell calls observe() every frame), for every screen that shows
// installs: the Install section, and the Install button of a finished download
class InstallsMonitor {
public:
	// True when a newer answer was read this call
	bool observe(const Snapshot &snapshot);
	const Installs &value() const { return value_; }
	uint64_t revision() const { return revision_; }        // grows with each answer read
	uint32_t answers() const { return answers_; }          // the worker's count of answers since the title started
	int64_t at_ms() const { return at_ms_; }
	// The items of one finished download
	std::vector<const Item *> items_of_job(int job_id) const;
	// Something in that finished download can be installed now
	bool job_installable(int job_id) const;

private:
	Installs value_;
	int64_t at_ms_ = 0;
	uint32_t answers_ = 0;
	uint64_t revision_ = 0;
};

// ---------- ShadowMountPlus ----------

struct Banner {
	bool show = false;
	std::string title;
	std::string body;
	bool problem = false;      // a warning colour (missing) rather than a note (limited)
};
// The first answer after the title starts is provisional (the service looks for ShadowMountPlus only once the title asks),
// so nothing is said until `settled`: a second answer has arrived, or ShadowMountPlus is there.
Banner banner_of(const Smp &smp, bool settled);

// What a setting that works through ShadowMountPlus (Install automatically after download) must say next to its switch: empty when
// ShadowMountPlus is there and new enough or when it is not known yet, else "Needs ShadowMountPlus" (not running) or "Needs a newer
// ShadowMountPlus". Like the banner, nothing is said before the answer is settled (a second answer, or it is there): the first one
// after the title starts is provisional.
std::string smp_requirement(const Smp &smp, int answers);

// ---------- drives ----------

struct Drive {
	std::string id, label, path;
	bool exists = false;
	int64_t free = 0, total = 0;
	bool read_only = false;
};
struct Destinations {
	bool known = false;
	bool available = false;
	std::string selected;      // the last chosen destination path
	std::vector<Drive> drives;
	std::string error;
};
Destinations parse_destinations(const json::Value &doc);
// The room an install needs on its drive: its size, 5 % more and 1 GiB (the service's own rule)
int64_t room_needed(int64_t size);
bool fits(const Drive &drive, int64_t size);
// The drive the picker starts on: the last one chosen when it is still listed, else the first
int selected_index(const Destinations &destinations);

// ---------- "Ready to install" ----------

// Once per finished download: when a job finishes the title looks at its items for a short while (the service classifies after the
// unpack) and says so when something in it can be installed. A job that was not expected, and one the title already
// announced, never gives a message.
class ReadyWatcher {
public:
	static constexpr int64_t kWaitMs = 30000;
	void expect(int job_id, int64_t now_ms);
	// the messages for this answer (usually none); `now_ms` is the clock of the answer
	std::vector<std::string> observe(const Installs &installs, int64_t now_ms);
	// true while a finished download is being waited for: the title keeps asking the service for its items
	bool waiting() const { return !waiting_.empty(); }

private:
	std::map<int, int64_t> waiting_;   // job id -> when to give up
	std::set<int> told_;
};

// ---------- cleaning up ----------

// What can be done to an item once it is on the list, besides its install button: take it off the list (deletes nothing), or
// delete its downloaded files (the game itself is never uninstalled). Both are always listed, so the menus keep their shape; each
// says whether it can be done now and, when it cannot, why in a sentence for a toast.
enum class TidyKind { RemoveFromList, DeleteFiles };
struct Tidy {
	TidyKind kind = TidyKind::RemoveFromList;
	std::string label;         // "Remove from list", "Delete downloaded files"
	bool enabled = true;
	std::string reason;        // why not, when it is not enabled
};
std::vector<Tidy> tidy_for(const Item &item);
// The console has this installed (installed from here, or already there before, or its files were removed after the install)
bool installed_on_console(const Item &item);
// What "Clear installed from list" takes off the list: the installed items that are not being worked on (the header's "installed")
std::vector<std::string> clearable_installed(const std::vector<Item> &items);
// What the console says of the game whose files are asked about: it has it, it has not, or the title does not know (a download that
// listed nothing installable)
enum class GameState { Installed, NotInstalled, Unknown };
GameState game_state_of(const std::vector<const Item *> &items);
// "Delete the downloaded files of Lantern Keeper (12.3 GB)? The installed game stays on your console." The size is left out when it
// is not known; the second sentence is "It is not installed, so you would need to download it again." for a game that is not
// installed, and "You would need to download it again." when it is not known
std::string delete_question(const std::string &name, int64_t size, GameState game);
// "Freed 12.3 GB": the toast after a delete (the service's `freed`)
std::string freed_text(int64_t bytes);
// What a failed request says as a toast: the service's own sentence
std::string failure_text(const Reply &reply);

// ---------- what a button sends, and how the service's refusals are met ----------

// The service's refusal of installs/add, read: a question to the user, an offer, or a sentence for a toast
struct Refusal {
	enum class Kind { None, Confirm, BaseFirst, Message } kind = Kind::None;
	std::string code;
	std::string sentence;      // the service's own words
	std::string base_path;
};
Refusal refusal_of(const Reply &reply);

// The question the screen asks for a refusal that needs an answer (or before something that cannot be undone with one press)
struct Prompt {
	bool open = false;
	std::string heading, body, yes, no;
	bool no_first = false;     // the focus starts on `no`: the safe choice
	bool about_all = false;    // the screen names no item under the heading: the question is about every install, or its body names the item
	bool danger = false;       // `yes` cannot be undone (it deletes files): the screen draws it as the destructive choice
};

// Sends an install and walks the service's guards: a refusal that wants a confirmation becomes a Prompt (answer(true) sends
// the request again with confirm=1), a patch without its base becomes the offer "Install the base game first"
// (base_first=1), any other refusal is a toast in the service's sentence. One install at a time is being asked.
class InstallFlow {
public:
	InstallFlow(ResultRouter &router, ToastQueue &toasts) : router_(router), toasts_(toasts) {}

	// `destination` is the chosen drive's folder for a game folder or image (empty for a package)
	void add(const Item &item, const std::string &destination);
	void cancel(const Item &item);
	void cancel_all();
	// Cancel all asks first: "yes" cancels every install that runs or waits (`count` of them), "no" keeps them
	void ask_cancel_all(int count);
	// Takes an item off the Install list. Asks first, in words that say the files stay; "yes" sends installs/dismiss. The
	// service never touches the files (it answers 409 while the item is being installed, which comes back as a toast).
	bool ask_dismiss(const Item &item);   // false: it is being installed, so it cannot be taken off (the reason is a toast)
	// Deletes the downloaded files of an item (never the installed game). Asks first, with the size and what stays: "yes" sends
	// installs/delete; on success the item leaves the list and a toast says how much was freed, a refusal is a toast in the
	// service's own words. An item that is busy or whose files are gone is not asked about: the reason is a toast instead.
	bool ask_delete_files(const Item &item);   // false: it could not be asked (the reason is a toast)
	// "Clear installed from list": every installed item leaves the list, nothing is deleted. Asks first; `paths` are the items.
	bool ask_clear_installed(const std::vector<std::string> &paths);   // false: nothing to clear (a toast says so)
	void rescan();

	const Prompt &prompt() const { return prompt_; }
	// The user's answer to the prompt: yes sends the request again with the guard's flag, no drops it
	void answer(bool yes);
	bool asking() const { return asking_ > 0; }
	// A request that was accepted since the last call (the screen refreshes its list)
	bool take_accepted();

private:
	void send(const std::string &path, const std::string &destination, bool confirm, bool base_first);
	ResultRouter &router_;
	ToastQueue &toasts_;
	Prompt prompt_;
	std::string path_, destination_;
	std::string base_path_;
	bool confirmed_ = false;
	enum class Ask { None, Confirm, BaseFirst, CancelAll, Dismiss, DeleteFiles, ClearInstalled };
	Ask pending_ = Ask::None;
	std::vector<std::string> clear_paths_;
	int asking_ = 0;
	bool accepted_ = false;
};

} // namespace dm::inst
