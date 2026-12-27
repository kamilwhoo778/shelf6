// The Install section's model, with no GPU and no kit: what the service lists as installable (GET installs), the drives
// an install can go to (GET installs/destinations), the words the screen shows for each state, what a button does, and
// how the service's refusals (a guard that wants a confirmation, a patch without its base) become a question or a toast.
// The screen (kit/install_section.cpp) draws from this; title/tests/test_installs.cpp tests it.
//
// The contract is the service's (src/smp.c, docs/TECHNICAL.md "Installs"): the title only reads those answers.
#pragma once

#include "client.hpp"
#include "downloads.hpp"
#include "question.hpp"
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
	std::string via;           // "shadowmountplus", "kraken" or "console"
	Cleanup cleanup = Cleanup::Off;
	bool deleted_after_install = false;
	bool confirmed = false;
	std::string kept_reason;
	bool deleting = false;     // its downloaded files are being deleted (the user asked): nothing can be done with it meanwhile
	bool partial = false;      // a deletion took only some of its files: it is not complete any more (it can still be deleted)

	// the files were removed after the install: it can not be installed again (the service answers 409 removed)
	bool removed() const { return deleted_after_install || cleanup == Cleanup::Deleted; }
	bool busy() const { return state == State::Starting || state == State::Queued || state == State::Installing; }
	bool folder_or_image() const { return source != Source::Pkg; }
};

struct Smp {
	bool kraken = false;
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

// A deletion of downloaded files the user asked for, as the service lists it (GET installs, "deletes"): it runs in the background, and
// its result stays in the list for a while
struct DeleteEntry {
	int epoch = 0;             // which run of the service gave it its id: the ids start at 1 with each run
	int id = 0;
	std::string state;         // "deleting", "done" or "failed"
	std::string kind;          // "item" (an Install item's files) or "job" (a whole download)
	std::string name, path;    // path: the Install item
	std::vector<int> jobs;     // the downloads whose files these are
	int64_t freed = 0;
	int removed_jobs = 0;
	std::string error, code;   // why it failed, in the service's words
	int64_t key() const;       // epoch and id together: never the same for two deletions, whether or not the service restarted
};

// The id of a deletion together with the run of the service that gave it
inline int64_t delete_key(int64_t epoch, int64_t id) {
	return (epoch << 32) | (id & 0xffffffffLL);
}
inline int64_t DeleteEntry::key() const {
	return delete_key(epoch, id);
}

struct Installs {
	bool known = false;        // an answer has been read
	int64_t revision = 0;
	Smp smp;
	Settings settings;
	std::vector<Item> items;   // the service's order
	int installing = 0;
	Queue queue;
	Current current;
	std::vector<DeleteEntry> deletes;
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
	int answers = 0;           // stream installs that need the player's answer
	int failed = 0;
	int installed = 0;
	int total = 0;
};
Counts counts_of(const std::vector<Item> &items);
// The same with the Stream Installs, for the header's line. `busy` stays what it was: the queue strip and its Cancel are about the
// downloaded ones.
Counts with_streams(Counts counts, const std::vector<dl::Item> &streams);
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

	// ---- deleting downloaded files: the service does it in the background and lists the result ----
	// The service accepted a deletion (its id): the title follows it until the list says how it went
	void expect_delete(int64_t key);
	// A deletion is being followed: the title keeps asking for the list
	bool deletes_waiting() const { return !pending_.empty(); }
	// The files of that download are being deleted now (the service's list)
	bool job_deleting(int job_id) const;
	// What the deletions that finished since the last call say, once each: "Freed 12.3 GB", or the service's reason
	struct DeleteNote {
		std::string text;
		bool ok = true;
	};
	std::vector<DeleteNote> take_delete_notes();

private:
	void follow_deletes();
	int64_t current_epoch() const;
	Installs value_;
	int64_t at_ms_ = 0;
	uint32_t answers_ = 0;
	uint64_t revision_ = 0;
	std::map<int64_t, int> pending_;   // deletion key -> how many answers did not list it (a restarted service forgets them)
	std::set<int64_t> told_;           // the interrupted deletions the user was told about (by key: ids start again with each run of the service)
	std::vector<DeleteNote> notes_;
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
Destinations parse_destinations(const json::Value &doc, bool images = false);
// The room an install needs on its drive: its size, 5 % more and 1 GiB (the service's own rule)
int64_t room_needed(int64_t size);
bool fits(const Drive &drive, int64_t size);
// The drive the picker starts on: the last one chosen when it is still listed, else the first
int selected_index(const Destinations &destinations);
// Keep the highlighted physical location across storage polls. -1 requires a new choice.
int follow_drive(const Destinations &before, int selected, const Destinations &after);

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
// What the service says a deletion would take (installs/delete with preview=1): the question the user is asked names exactly this, and
// the token ties the deletion to it
struct DeletePreview {
	bool valid = false;
	std::string token;
	bool job = false;          // a whole download (and every download that shares its folder), not one Install item
	int64_t bytes = 0;         // measured on disk now
	int64_t files = 0, folders = 0;
	int jobs = 0;              // the downloads of the Downloads list that go with it
	int items = 0;             // the Install items inside it
	bool unpacked = false;     // it holds an unpacked game (or archives that were unpacked)
	bool installed = false;    // one of those items is installed on the console
	std::vector<std::string> paths;
};
DeletePreview parse_delete_preview(const json::Value &doc);
// "Delete the downloaded files of Lantern Keeper: 20 files and the unpacked game, 84.0 GB, shared by 20 downloads? The installed
// game stays on your console." The scope is the service's own measurement; the parts that do not apply are left out (the
// unpacked game, the downloads that share the folder). The last sentence is "It is not installed, so you would need to download it
// again." for a game that is not installed, and "You would need to download it again." when it is not known. `listed` is what the
// Install list says of the items of that download (game_state_of): together with the service's own answer, installed when either says so
std::string delete_question(const std::string &name, const DeletePreview &scope, GameState listed = GameState::Unknown);
// What the console says of the game of a deletion: from the Install items inside it when the service lists them, else not known
GameState scope_game_state(const DeletePreview &scope);
// The two answers together: installed when either says so, not installed when one says that and none says installed
GameState merged(GameState a, GameState b);
// "Freed 12.3 GB": the toast after a delete (the service's `freed`)
std::string freed_text(int64_t bytes);
// What a failed request says as a toast: the service's own sentence
std::string failure_text(const Reply &reply);
// The same for the request that asks for the deletion itself (it is answered at once, and only queues it): when it got no answer the
// deletion may or may not have started, which the list shows
std::string delete_failure_text(const Reply &reply);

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
	std::string subject;       // what it is about, under the heading, when that is not an item of the list (a Stream Install)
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
	bool ask_cancel_all(int count);   // false: another question is being prepared (a toast says wait)
	// Takes an item off the Install list. Asks first, in words that say the files stay; "yes" sends installs/dismiss. The
	// service never touches the files (it answers 409 while the item is being installed, which comes back as a toast).
	bool ask_dismiss(const Item &item);   // false: it is being installed, so it cannot be taken off (the reason is a toast)
	// Deletes the downloaded files of an item (never the installed game). First asks the service what that would take (the files, the
	// bytes on disk), and then the user, in words that say it: "yes" asks for exactly that (with the service's token) and the service
	// does it in the background. The item shows "Deleting..." and the result comes in the list the title polls (a toast says how much was
	// freed); a refusal, and a scope that changed meanwhile, is a toast in the service's own words. An item that is busy or whose files
	// are gone is not asked about: the reason is a toast instead.
	bool ask_delete_files(const Item &item);   // false: it could not be asked (the reason is a toast)
	// The keys (delete_key) of the deletions the service accepted since the last call (the title follows them: InstallsMonitor::expect_delete)
	std::vector<int64_t> take_deletes();
	// "Clear installed from list": every installed item leaves the list, nothing is deleted. Asks first; `paths` are the items,
	// `streams` is how many Stream Installs go with them.
	bool ask_clear_installed(const std::vector<std::string> &paths, int streams = 0);   // false: nothing to clear (a toast says so)
	// What a Stream Install offers (dl::actions_for): Stop and Answer ask first, Remove from list is sent at once. True when it asked.
	bool run_stream(const dl::Item &item, const dl::Action &action);
	void rescan();

	const Prompt &prompt() const { return prompt_; }
	// The user's answer to the prompt: yes sends the request again with the guard's flag, no drops it
	void answer(bool yes);
	// Circle: the question closes without an answer. (For most that is a no, but "Don't install" takes a Stream Install off the list.)
	void close() {
		prompt_ = Prompt();
		pending_ = Ask::None;
	}
	// Which button of the open question has the pad (0 yes, 1 no). Whenever a question opens, or another takes its place, it is the safe
	// one, so a press meant for the question that was there cannot answer the one that came.
	int focus() const { return focus_.index(); }
	void focus_to(int index) { focus_.move_to(index); }
	// The press of the confirm button: it answers with the button that has the pad. True when that was yes.
	bool press();
	// The service is working out what a deletion would take: nothing else is asked until it has answered
	bool preparing() const { return gate_.previewing(); }
	// Time passes (the screen calls it every frame): when the service takes a while to say what a deletion would take, a toast says it is checking
	void tick(float dt);
	bool asking() const { return asking_ > 0; }
	// A request that was accepted since the last call (the screen refreshes its list)
	bool take_accepted();

private:
	void send(const std::string &path, const std::string &destination, bool confirm, bool base_first);
	void send_stream(const dl::Item &item, dl::ActionKind kind, const std::string &text = std::string());
	bool may_ask();   // false: the service is still working out what a deletion would take (a toast says so)
	ResultRouter &router_;
	ToastQueue &toasts_;
	Prompt prompt_;
	std::string path_, destination_;
	std::string base_path_;
	std::string delete_token_, delete_path_;   // what the open question is about: the token and the item (never another action's path_)
	QuestionGate gate_;
	QuestionFocus focus_;
	std::vector<int64_t> deletes_;
	bool confirmed_ = false;
	enum class Ask { None, Confirm, BaseFirst, CancelAll, Dismiss, DeleteFiles, ClearInstalled, Stream };
	Ask pending_ = Ask::None;
	std::vector<std::string> clear_paths_;
	int clear_streams_ = 0;
	dl::Item stream_;                          // the Stream Install the open question is about, and what yes does
	dl::ActionKind stream_action_ = dl::ActionKind::Remove;
	int asking_ = 0;
	bool accepted_ = false;
};

} // namespace dm::inst
