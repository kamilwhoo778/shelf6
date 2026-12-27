// The provider libraries in motion: it asks the service for each provider's pages through the ResultRouter (all of
// them, one page after the other for each source: the user's whole cloud, no button to press), keeps what came back
// (library.hpp decides what it means), reads Premiumize download groups two at a time,
// loads a Real-Debrid torrent's files when its details open, and runs a Download all or an Install and reports
// how it went. One hub serves every provider section, so a search over All providers and a section left
// and entered again both find the data already there.
//
// Nothing here blocks: every call is a request on the worker's queue. An answer that arrives for a load that
// was replaced since (a refresh, a sign-out, a newer page) is dropped by its version. The screens only read:
// update() once a frame, then listing(), inventory(), and so on.
//
// A library that has loaded keeps itself current (keep_fresh, below): a light refresh of the first page now and then, and
// a whole reload in the background every 15 minutes, so a download added in the cloud shows up without a button.
#pragma once

#include "library.hpp"
#include "results.hpp"

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dm {

class LibraryHub : public lib::GroupLookup {
public:
	LibraryHub(ResultRouter &router, ToastQueue &toasts);

	// Once a frame, before anything reads: the service's status (who is signed in, the download folder). A provider
	// that signed out loses what was loaded for it.
	void update(const Snapshot &snapshot);

	bool signed_in(lib::Provider p) const { return signed_in_[static_cast<int>(p)]; }
	bool refused(lib::Provider p) const { return refused_[static_cast<int>(p)]; }   // signed in, but the provider no longer accepts it
	// false when the build cannot sign in to the provider (the service says so in its status)
	bool sign_in_available(lib::Provider p) const { return sign_in_available_[static_cast<int>(p)]; }
	// The folder downloads go to: the service's default_folder
	const std::string &folder() const { return folder_; }
	bool month_first() const { return month_first_; }

	// ---- loading ----
	// Loads what is not loaded yet for a provider: the first page of each source, and then every page after it, each
	// asked for as the one before arrives, whatever the screens do (idempotent: call it every frame, it asks nothing
	// twice). A source stops at lib::kMaxItems entries (it says so in the log), or on a failed page, which keeps what is
	// loaded and shows as a failure of that source.
	void ensure(lib::Provider p);
	// Asks the provider again, for every source (web: Refresh), and drops what a chain in flight would add. A source
	// that stopped on a failed page goes on from that page instead of starting over.
	void refresh(lib::Provider p);
	// A source that failed goes on from the page that failed (from the start when nothing had arrived)
	void retry(lib::Provider p, lib::Source s);
	// Premiumize: read every group's files again after a failure (web: Retry files)
	void reload_files();

	// ---- staying current ----
	// A library that has loaded (every source complete) refreshes itself while it is on screen, so new cloud downloads show up without a
	// button. Time comes from the source's now_ms() (the steady clock on the console, the ticked time of a scripted source), or from set_clock().
	//   When: a provider that is selected on the rail or entered, and whose list is older than 60 s; every 2 minutes while it is on
	//   screen; when the title is back in front or the service answers again, if older than 60 s. Never while a load or a refresh of that
	//   provider is running: one at a time. An All providers view puts every signed-in provider on screen.
	//   How, per source (the sources of one provider need not agree): a light refresh asks only the first page of a source whose list is
	//   newest first (a second page only when the whole first page was new, and a whole read of that source when the second was too) and
	//   merges it: new entries lead, changed ones are updated in place, the rest stays. Every 15 minutes the source is also read whole in
	//   the background, after its light refresh, which is what lets a deleted item disappear: the held list is replaced when the new one is
	//   complete, with no loading state in between. A source that is not newest first (Premiumize, or one whose entries are not in date
	//   order) is read whole at every tick instead; the log says once when a source falls back to it. A whole read that fails (a page that
	//   keeps failing) keeps the list, is asked again after 2 minutes, then 4, 8 and at most 15, and never stops the light refresh of the
	//   source. A failed refresh says nothing on screen: it is logged (once in 10 minutes) and the next tick tries again.
	//   The screens keep what the user is on: the listing is keyed, so the focused entry, an open details panel, the search and the sort stay.
	static constexpr int64_t kStaleMs = 60 * 1000;      // a list older than this is refreshed when its provider is selected or entered
	static constexpr int64_t kTickMs = 2 * 60 * 1000;   // while on screen, a refresh every this long
	static constexpr int64_t kFullMs = 15 * 60 * 1000;  // a whole reload in the background at most every this long (also the longest wait after a failed one)
	static constexpr int64_t kLogEveryMs = 10 * 60 * 1000;   // a failed refresh is logged at most this often per provider
	static constexpr int kPageRetries = 2;   // a page of a whole read that fails is asked again this many times before the read gives up
	using Visible = std::array<bool, lib::kProviderCount>;
	struct Screen {
		Visible on = {};        // the providers whose library is on screen: the one selected on the rail, or every signed-in one in an All providers view
		bool entered = false;   // this frame the pad moved from the rail into the content
	};
	// Once a frame while a library screen is up, after update()
	void keep_fresh(const Screen &screen);
	// No library screen is up any more: the next one shown counts as selected
	void left();
	// The title is back in front after being away: what is on screen is refreshed (when older than 60 s) at the next keep_fresh. A service
	// that answers again after being gone (update() sees it) counts the same.
	void came_back() { back_ = true; }
	// The text under the library header ("Updated just now", "Updated 3 min ago"): the oldest of the providers in scope that have loaded.
	// Empty while none has.
	std::string updated_text(lib::Provider current, bool all) const;
	// The clock of the timers, when not the source's
	void set_clock(std::function<int64_t()> clock) { clock_ = std::move(clock); }
	int64_t now_ms() const { return clock_(); }

	// ---- the library ----
	struct Failure {
		lib::Provider provider;
		lib::Source source;
		std::string message;
	};
	struct Listing {
		std::vector<const lib::Entry *> rows;  // what matches, in order
		size_t loaded = 0;                     // entries loaded in scope before the search text applies
		bool loading = false;                  // some source is being asked
		bool partial = false;                  // not everything is loaded: a source failed, or has more pages
		bool fetching = false;                 // pages are still coming: a source is being asked or its next page is about to be
		bool capped = false;                   // a source stopped at the page bound with pages left
		size_t fetched = 0;                    // entries received so far in scope, ready or not
		uint64_t revision = 0;                 // changes whenever what the hub holds does
		std::vector<Failure> failures;
		int files_pending = 0;                 // Premiumize groups still being read
		bool files_failed = false;
		std::string status;                    // the line above the grid
	};
	// The entries of `current`, or of every signed-in provider when `all`, matching `query`, in `sort` order.
	// The pointers stay valid until the next update().
	const Listing &listing(lib::Provider current, bool all, const std::string &query, lib::Sort sort, const lib::QuickSet &quick = {}) const;
	const lib::Entry *find(const std::string &key) const;

	// ---- a search result that was added to the cloud ----
	// The item in the service's answer (POST search/add, action open), kept so that it opens like any other: find(), inventory() and every
	// plan work on it, whether its library was read or not. Its key, or empty when the answer holds no item (it is not ready yet).
	std::string open_hoster(lib::Provider p, const std::string &key, const std::string &title,
	                        const std::string &link, const json::Value &reply);
	std::string open_added(lib::Provider p, const json::Value &reply);
	static bool check_after_add(lib::Provider p) { return p == lib::Provider::RealDebrid || p == lib::Provider::AllDebrid; }
	// Both search surfaces use this path. One deferred check for the returned ID, never a second add.
	using AddedHandler = std::function<void(const Reply &)>;
	void add_result(lib::Provider p, Request request, AddedHandler handler);
	// Something was added to this provider's cloud: its library is looked at again the next time it is shown, however new the list is
	void added(lib::Provider p) { fresh_[static_cast<int>(p)].added = true; }

	// ---- details ----
	// Starts what the entry's file list needs (Real-Debrid reads its info, a Premiumize group its folders, an AllDebrid torrent without files asks for them)
	void load_inventory(const lib::Entry &e, bool retry = false);
	lib::Inventory inventory(const lib::Entry &e) const;
	struct Files {
		bool loading = false;
		std::string error;
	};
	// A Premiumize entry's files: loading, or why not (the cards say "Calculating size...")
	Files files_state(const lib::Entry &e) const;

	// ---- doing ----
	// Runs a plan of downloads: they queue one after another. Toasts tell how it went.
	// debrid-manager: Task 8. `folder` (empty: the service's default) is where the downloads go: the one the folder picker chose.
	void start(const lib::Plan &plan, const std::string &folder = std::string());
	// debrid-manager: Task 8. Reads the date format again (Settings may have changed it since the library was last open)
	void reload_settings() {
		settings_asked_ = false;
		load_settings();
	}
	int working() const { return static_cast<int>(runs_.size()) + installs_; }

	// ---- installing packages (lib::InstallRun): one at a time, shown by the dialog of the library screen ----
	void begin_install(const lib::Plan &plan);   // checks every package, then waits for the player; a plan that is not ok says why in a toast
	const lib::InstallRun *install() const { return install_ ? &*install_ : nullptr; }   // what the dialog shows; null: nothing (left)
	void confirm_install();                      // yes. When all is added it goes away by itself, with a toast
	void retry_install();                        // after stopped(): goes on where it stopped
	void leave_install();                        // the dialog was closed: packages being added go on, a question that was not answered is dropped

	// ---- a download that does not fit its folder ----
	// A run whose folder cannot hold what is left does not give up: it waits here for the user to say where the rest goes. The offer
	// lists the other drives that hold it (the roomiest first, counted by the service the way it counts every download), or says
	// that none does. One question at a time (the next one comes when this is answered); null while nothing is asked.
	const SpaceOffer *space_offer() const { return offers_.empty() ? nullptr : &offers_.front().offer; }
	// What the question is about: the entry's name, or "3 downloads"
	const std::string &space_offer_title() const;
	// Queues the rest into the drive's folder of that choice, or into a folder the picker chose
	void choose_space(size_t index);
	void choose_space_folder(const std::string &folder);
	// Cancel: the rest is not queued
	void dismiss_space();

	// For the group lookup of merge_premiumize
	const lib::GroupInfo *group(const std::string &id) const override;

private:
	struct Group {
		lib::GroupCollector collector;
		explicit Group(std::string root) : collector(std::move(root)) {}
	};
	struct RdInfo {
		bool loading = false;
		std::string error;
		lib::Inventory inventory;
		bool have = false;
	};
	struct Run {
		lib::QueueRun queue;
		std::string title;
		Run(std::vector<DownloadSpec> jobs, std::string folder, std::string t) : queue(std::move(jobs), std::move(folder)), title(std::move(t)) {}
	};

	struct Offer {
		std::vector<DownloadSpec> rest;
		SpaceOffer offer;
		std::string title;
	};
	void queue_rest(const std::string &folder);

	// ---- staying current (private) ----
	struct Fresh {
		bool known = false;     // the list has loaded and was stamped: the library is current as of `at`
		int64_t at = 0;         // when the library was last known current (a load or a refresh that finished without a failure)
		int64_t tried = 0;      // when the last refresh began (the 2 minute ticks count from here)
		int64_t logged = -1;    // when a failure was last logged (negative: never)
		bool shown = false;     // was on screen at the last keep_fresh
		bool added = false;     // the search put something in this cloud since the last refresh
		uint32_t attempt = 0;   // grows with every refresh begun and with every load: an answer of an older attempt is dropped
		int pending = 0;        // sources of the running refresh that have not finished
		bool failed = false;    // a source could not be checked: the library is not known current as of this refresh
		size_t news = 0;        // entries that came in during the running refresh
	};
	// What the refresh keeps for each source: sources of one provider differ in what they list, in what they cost, and in what fails
	struct Part {
		int64_t full = 0;         // when this source's list was last read whole (the 15 minutes count from here)
		int64_t whole_after = 0;  // a whole read that failed is not asked again before this
		int64_t whole_wait = 0;   // how long the next failure of a whole read makes it wait (0: it has not failed since it worked)
		bool whole_logged = false;   // the log said this source is read whole at every tick, for want of an order
		bool light_ok = false;    // the light refresh of the running refresh worked: the list holds what is new
		bool whole_next = false;  // a whole read of it follows the light refresh (it is due, or the light refresh found no end to what was new)
		int page_retries = 0;     // pages of the running whole read asked again
	};
	Part &part_of(lib::Source s) { return parts_[static_cast<size_t>(s)]; }
	bool settled(lib::Provider p) const;
	bool busy(lib::Provider p) const;
	void settle(lib::Provider p);   // the first load or a user's refresh ended: stamp the library as current
	void forget_refresh(lib::Provider p);   // a load starts, or the provider signed out: the refresh in flight is of no use
	void start_refresh(lib::Provider p);
	void start_light(lib::Provider p, lib::Source s, uint32_t attempt);
	void submit_light(lib::Provider p, lib::Source s, uint32_t attempt, bool second, Request request);
	void light_done(lib::Provider p, lib::Source s, uint32_t attempt);   // a light refresh ended: the whole read that follows it, or the source is done
	void start_whole(lib::Provider p, lib::Source s, uint32_t attempt);
	void submit_whole(lib::Provider p, lib::Source s, uint32_t attempt, uint32_t generation, Request request);
	void adopt_whole(lib::Provider p, lib::Source s);
	void whole_failed(lib::Provider p, lib::Source s, const std::string &why);
	void source_done(lib::Provider p, uint32_t attempt);
	void finish_refresh(lib::Provider p);
	void refresh_failed(lib::Provider p, lib::Source s, const std::string &why);
	void log_failure(lib::Provider p, lib::Source s, const std::string &text);
	void drop_stale_details(lib::Source s, const lib::Refreshed &r);

	lib::SourceList &list(lib::Source s) { return lists_[static_cast<size_t>(s)]; }
	const lib::SourceList &list(lib::Source s) const { return lists_[static_cast<size_t>(s)]; }
	void load(lib::Source s, bool fresh, bool more);
	void submit(lib::Source s, Request request);   // sends a page's request; the answer is applied, and a too-large page asked again smaller
	void finished(lib::Source s);
	void next_page(lib::Source s);
	void clear(lib::Provider p);
	void start_groups();
	void pump_groups();
	void apply_group(const std::string &id);
	void pump_run(const std::shared_ptr<Run> &run);
	void pump_install(const std::shared_ptr<lib::InstallRun> &run);
	void load_settings();
	void changed() { revision_++; }

	ResultRouter &router_;
	ToastQueue &toasts_;
	std::vector<lib::SourceList> lists_;
	bool signed_in_[lib::kProviderCount] = {};
	bool refused_[lib::kProviderCount] = {};
	bool sign_in_available_[lib::kProviderCount] = {true, true, true, true};
	bool status_known_ = false;
	std::string folder_;
	bool month_first_ = false;
	bool settings_asked_ = false;

	std::map<std::string, std::unique_ptr<Group>> groups_;
	std::vector<std::string> group_order_;
	uint32_t epoch_ = 0;           // grows when files must be read again; older answers are dropped
	int reads_ = 0;                // folder reads in flight (at most kMaxReads)
	std::map<std::string, RdInfo> rd_info_, ad_info_;   // by the torrent's id
	std::map<std::string, RdInfo> *info_of(lib::Source s) { return s == lib::Source::RdTorrents ? &rd_info_ : s == lib::Source::AdMagnets ? &ad_info_ : nullptr; }
	std::vector<std::shared_ptr<Run>> runs_;
	std::deque<Offer> offers_;
	std::shared_ptr<lib::InstallRun> install_;   // the one on screen
	int installs_ = 0;                           // runs that are adding their packages, on screen or not

	struct AddedCheck {
		lib::Provider provider;
		std::string id;
		int64_t due;
		uint32_t account, service;
		Reply added;
		AddedHandler finish;
	};
	std::deque<AddedCheck> checks_;
	std::array<uint32_t, lib::kProviderCount> accounts_{};
	bool current(const AddedCheck &check) const;
	void check_additions();
	std::optional<lib::Entry> added_;   // the search result opened last (open_added)

	uint64_t revision_ = 1;
	// find() by key without walking every entry: built when asked, after the library changed
	mutable std::unordered_map<std::string, std::pair<size_t, size_t>> index_;   // key -> (source, place in its items)
	mutable uint64_t index_revision_ = 0;
	struct Cache {
		uint64_t revision = 0;
		lib::Provider provider = lib::Provider::TorBox;
		bool all = false;
		std::string query;
		lib::Sort sort = lib::Sort::DateDesc;
		unsigned quick = 0;
		Listing listing;
	};
	mutable Cache cache_;

	static constexpr int kMaxReads = 2;

	std::function<int64_t()> clock_;
	Fresh fresh_[lib::kProviderCount];
	// a whole reload in the background reads into a list of its own, which replaces the held one when it is complete
	std::vector<std::unique_ptr<lib::SourceList>> shadows_;
	uint32_t shadow_generation_[lib::kSourceCount] = {};
	Part parts_[lib::kSourceCount];
	bool back_ = false;
	bool connected_ = false;
	bool updated_ = false;     // update() has run: a first connection is not a reconnection
	uint32_t service_epoch_ = 0;
};

} // namespace dm
