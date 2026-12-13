// The provider libraries in motion: it asks the service for each provider's pages through the ResultRouter (all of
// them, one page after the other for each source: the user's whole cloud, no button to press), keeps what came back
// (library.hpp decides what it means), reads Premiumize download groups two at a time,
// loads a Real-Debrid torrent's files when its details open, and runs a Download all or an Install and reports
// how it went. One hub serves all three provider sections, so a search over All providers and a section left
// and entered again both find the data already there.
//
// Nothing here blocks: every call is a request on the worker's queue. An answer that arrives for a load that
// was replaced since (a refresh, a sign-out, a newer page) is dropped by its version. The screens only read:
// update() once a frame, then listing(), inventory(), and so on.
#pragma once

#include "library.hpp"
#include "results.hpp"

#include <deque>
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

	// ---- details ----
	// Starts what the entry's file list needs (Real-Debrid reads its info, a Premiumize group its folders)
	void load_inventory(const lib::Entry &e, bool retry = false);
	lib::Inventory inventory(const lib::Entry &e) const;
	struct Files {
		bool loading = false;
		std::string error;
	};
	// A Premiumize entry's files: loading, or why not (the cards say "Calculating size...")
	Files files_state(const lib::Entry &e) const;

	// ---- doing ----
	// Runs a plan: downloads queue one after another, an install is one call. Toasts tell how it went.
	// debrid-manager: Task 8. `folder` (empty: the service's default) is where the downloads go: the one the folder picker chose.
	void start(const lib::Plan &plan, const std::string &folder = std::string());
	// debrid-manager: Task 8. Reads the date format again (Settings may have changed it since the library was last open)
	void reload_settings() {
		settings_asked_ = false;
		load_settings();
	}
	int working() const { return static_cast<int>(runs_.size()) + installs_; }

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
	void load_settings();
	void changed() { revision_++; }

	ResultRouter &router_;
	ToastQueue &toasts_;
	std::vector<lib::SourceList> lists_;
	bool signed_in_[lib::kProviderCount] = {false, false, false};
	bool sign_in_available_[lib::kProviderCount] = {true, true, true};
	bool status_known_ = false;
	std::string folder_;
	bool month_first_ = false;
	bool settings_asked_ = false;

	std::map<std::string, std::unique_ptr<Group>> groups_;
	std::vector<std::string> group_order_;
	uint32_t epoch_ = 0;           // grows when files must be read again; older answers are dropped
	int reads_ = 0;                // folder reads in flight (at most kMaxReads)
	std::map<std::string, RdInfo> rd_info_;
	std::vector<std::shared_ptr<Run>> runs_;
	std::deque<Offer> offers_;
	int installs_ = 0;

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
};

} // namespace dm
