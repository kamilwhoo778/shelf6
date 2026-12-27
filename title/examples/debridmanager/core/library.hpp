// The provider libraries, without a screen: one entry model for TorBox, Real-Debrid, Premiumize and AllDebrid, the way
// each provider's answer becomes entries, sorting, search, paging, Premiumize download groups, and the
// downloads a "Download all" or a single file turns into. It matches the library logic of the 1.x web UI
// (the comments name the web UI's function each part follows), so the title and the old page agreed. No kit, no Vulkan and no network: the hub (library_hub.hpp) asks the service, this decides.
#pragma once

#include "client.hpp"
#include "json.hpp"
#include "shell_model.hpp"
#include "space_offer.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

namespace dm::lib {

// A size or a date the provider did not give. It sorts last and is shown as unknown, never as a zero.
inline constexpr int64_t kUnknown = -1;

// ---------- providers and their sources ----------

enum class Provider { TorBox, RealDebrid, Premiumize, AllDebrid };
inline constexpr int kProviderCount = 4;

const char *provider_id(Provider p);     // the service's id: "torbox", "realdebrid", "premiumize"
const char *provider_title(Provider p);  // "TorBox", "Real-Debrid", "Premiumize", "AllDebrid"
SectionId section_of(Provider p);
bool provider_of(SectionId id, Provider &out);  // false for Downloads, Install and Settings

// A provider's library is the sum of its sources (web: providerKeys).
enum class Source { Torrents, WebDownloads, Usenet, RdTorrents, RdHistory, PmCloud, PmTransfers, AdMagnets, AdLinks };
inline constexpr int kSourceCount = 9;
const char *source_key(Source s);    // "torrents", "webdl", "usenet", "rd-torrents", "rd-history", "pm-cloud", "pm-transfers"
const char *source_label(Source s);  // the badge: "Torrent", "Web", "Usenet", "History", "Cloud item", "Transfer"
const char *source_name(Source s);   // for a failure message: "torrents", "web downloads", "usenet", "torrents", "history", "cloud", "transfers"
Provider source_provider(Source s);
std::vector<Source> sources_of(Provider p);

// ---------- text helpers (web: dirOf, baseOf, isPkg, size) ----------

std::string dir_of(std::string_view path);   // "a/b/c.txt" -> "a/b"; "" for a bare name
std::string base_of(std::string_view path);  // "a/b/c.txt" -> "c.txt"
bool is_disk_image(std::string_view name);
bool is_pkg(std::string_view name);          // ends in .pkg, any case
bool is_archive(std::string_view name);      // .zip .rar .rNN .sNN
std::string lower(std::string_view text);    // ASCII lower case
// Case-insensitive comparison in which a run of digits counts by its value ("file2" < "file10"): web's
// localeCompare(..., {numeric: true, sensitivity: "base"}). Negative, zero or positive.
int natural_compare(std::string_view a, std::string_view b);

// A number the provider gave: a finite value of zero or more (a numeric string counts), else kUnknown.
int64_t number_of(const json::Value &v);
// A moment as milliseconds since 1970: a number or numeric string is seconds, anything else an ISO 8601 date
// ("2024-05-01T10:00:00Z", "...+02:00", "2024-05-01"). kUnknown when there is none (web: instant).
int64_t instant_of(const json::Value &v);
// "05/01/24" with month_first, else "01/05/24"; empty for an unknown date (web: formatLibraryDate). UTC.
std::string format_date(int64_t ms, bool month_first);

// ---------- entries ----------

// One file of an entry: a TorBox file, a Premiumize file of a download group, a Real-Debrid file.
struct FileEntry {
	std::string id;        // TorBox file id, Premiumize file id, Real-Debrid file id
	std::string path;      // the path the provider gave, with its folders; isPkg looks at it
	std::string label;     // what the list shows (web: short_name || name, relative_path, path)
	std::string job_name;  // the name its download is queued under
	int64_t size = kUnknown;
	std::string link;      // Real-Debrid: the link for this file
};

enum class State { Ready, Busy, Failed };

// One row of a library, whichever provider it came from (web: Library.normalize and its _fields).
struct Entry {
	Provider provider = Provider::TorBox;
	Source source = Source::Torrents;
	std::string key;       // "provider:source:id": ids from different sources never collide
	std::string id;
	std::string name;      // "(no name)" when the provider gave none
	int64_t size = kUnknown;
	int64_t added = kUnknown;  // milliseconds since 1970
	State state = State::Ready;
	std::string state_text;    // "ready", "downloading 40%", "Failed"
	bool ready = false;        // the library lists only entries that are ready (web: libraryReady)
	std::string message;       // Premiumize transfer message
	std::string host;          // Real-Debrid history: where the link came from
	// the files the list itself carried: TorBox. Others fill in from the details (Real-Debrid) or the group
	std::vector<FileEntry> files;
	bool hosted = false;      // temporary Browse inventory, resolved from a host link
	bool has_files = false;    // `files` is the provider's own list
	// Real-Debrid torrents
	std::vector<std::string> links;
	std::string link;          // Real-Debrid history: the single link
	// Premiumize: the cloud object an entry stands for. A cloud folder is a download group; a transfer is
	// linked to a cloud file or folder by file_id / folder_id.
	bool group = false;        // a Premiumize cloud container: its files are read separately
	std::string target;        // the cloud object's id (own id for a cloud entry, file_id/folder_id for a transfer)
};

// What an entry offers (web: itemCard's `multiple` and the buttons each renderer builds)
struct Capabilities {
	bool multiple = false;     // View files and Download all, instead of a single Download
	bool zip = false;          // TorBox: As one ZIP (a multi-file item)
	bool single_pkg = false;   // a single file that is a .pkg: Install
};
Capabilities capabilities(const Entry &e);

// The rows of a provider's reply, as entries. `source` says how to read it:
//   TorBox: data[] (or data as one object), Real-Debrid: data[], Premiumize cloud: folders[] then files[],
//   Premiumize transfers: transfers[].
std::vector<Entry> parse_rows(Source source, const json::Value &reply);
// Real-Debrid's reported total, or kUnknown (web: r.total >= 0 ? r.total : null)
int64_t reply_total(const json::Value &reply);
// A single checked torrent, with usable files or Real-Debrid's unpaired links.
std::optional<Entry> ready_transfer(Provider provider, const json::Value &info);
// Is the entry ready to list? (web: libraryReady)
bool library_ready(const Entry &e);
std::optional<Entry> hoster_entry(Provider provider, const std::string &key, const std::string &title,
                                  const std::string &link, const json::Value &response);

// ---------- sorting and search ----------

enum class Sort { NameAsc, NameDesc, SizeDesc, SizeAsc, DateDesc, DateAsc };
inline constexpr int kSortCount = 6;
const char *sort_label(Sort s);  // "Name A to Z", "Name Z to A", "Largest first", "Smallest first", "Newest first", "Oldest first"
// Is a before b? Names compare naturally; a size or date that is unknown comes after every known one in both
// directions; ties go to the key (web: Library.compare).
bool before(const Entry &a, const Entry &b, Sort sort);
void sort_entries(std::vector<const Entry *> &entries, Sort sort);

// Case-insensitive substring of the name or of any file's name or path; a match on a file keeps its entry
// (web: Library.matches). An empty query matches everything.
bool matches(const Entry &e, std::string_view query);

// ---------- quick filters (the 1.x web UI's quick filters) ----------

// Release names say what a thing is for: the platform, its title ID (CUSA = PS4, PPSA = PS5), FPKG or a .pkg file.
enum class Quick { Ps4, Ps5, Fpkg, Pkg, Ppsa };
inline constexpr int kQuickCount = 5;
const char *quick_label(Quick q);  // "PS4", "PS5", "FPKG", "PKG", "PPSA"

// The filters that are on. PS4 and PS5 together mean either; FPKG, PKG and PPSA each narrow what is left.
struct QuickSet {
	bool on[kQuickCount] = {false, false, false, false, false};
	bool has(Quick q) const { return on[static_cast<int>(q)]; }
	void toggle(Quick q) { on[static_cast<int>(q)] = !on[static_cast<int>(q)]; }
	bool any() const {
		for (bool b : on)
			if (b)
				return true;
		return false;
	}
	unsigned mask() const {
		unsigned m = 0;
		for (int i = 0; i < kQuickCount; i++)
			if (on[i])
				m |= 1u << i;
		return m;
	}
};

// The text the filters read: the entry's name and its files' names and paths, one to a line (web: the `text` of matches)
std::string quick_text(const Entry &e);
// Does one filter's pattern occur in the text? (the five regexes of the 1.x web UI, without a regex engine)
bool quick_pattern(Quick q, std::string_view text);
// All the filters that are on, combined by the rule above; no filter on matches everything
bool quick_matches(std::string_view text, const QuickSet &on);
// The search text and the filters together (web: Library.matches(item, query, on))
bool matches(const Entry &e, std::string_view query, const QuickSet &on);

// ---------- paging ----------

// One source's pages: what is loaded, whether more is there, and how the next request is made (web: loadSource).
// TorBox pages by offset (250 a page, done when a page comes back short), Real-Debrid by page number (100 torrents or
// 1000 history entries, done when the reported total is reached), Premiumize in one piece. A TorBox torrent carries its
// file list, so a page of big packs can be more than the title reads (16 MiB): the page that comes back too large is
// asked for again at the same place at half the size (250, 125, 62, 31; Real-Debrid 1000, 500, ... 31; AllDebrid 200, 100, 50, 31) and the load goes on
// at that size until it is started again. Only a page that is too large at kMinPage fails. The hub asks for every page by
// itself (library_hub.hpp); kMaxItems bounds one source's chain.
inline constexpr int kTorBoxPage = 250;
// Large /torrents responses can omit most links even for completed items.
inline constexpr int kRdTorrentPage = 100;
inline constexpr int kRdPage = 1000;
inline constexpr int kAdPage = 200;   // AllDebrid's torrents carry their files, as TorBox's do; the service pages the list
inline constexpr int kMinPage = 31;
// Pairs of dated neighbours a list needs before its order is judged by its entries (SourceList::ordered_newest_first)
inline constexpr size_t kOrderSample = 10;
inline constexpr size_t kMaxItems = 100000;   // entries of one source per load: more are left (the hub logs it)
inline int page_size(Source s) {
	switch (s) {
	case Source::RdTorrents: return kRdTorrentPage;
	case Source::RdHistory: return kRdPage;
	case Source::AdMagnets:
	case Source::AdLinks: return kAdPage;
	default: return kTorBoxPage;
	}
}

// ---------- keeping a loaded list current ----------

// Is the provider's list newest first, so that what was added since the list was read comes before everything the title holds? Then a
// refresh needs only its first page. TorBox lists by creation date and Real-Debrid by date added, newest first (neither documents it, so
// SourceList::ordered_newest_first() checks the loaded dates before a refresh relies on it); Premiumize's cloud and transfers are one
// list each, with no order to lean on. A source that is not newest first is read again whole.
bool newest_first(Source s);

// What a refresh changed in a list
struct Refreshed {
	size_t added = 0;       // entries the list did not hold
	size_t news = 0;        // of the entries added, and of the held ones that became listable, those the library lists (what a "N new" note counts)
	size_t changed = 0;     // entries the list held whose row is different now (progress, state, size, name)
	size_t removed = 0;     // entries the list held that the provider no longer lists (a whole reload only)
	size_t rows = 0;        // light: the rows the page held
	bool all_new = false;   // light: every row of the page was new
	bool full_page = false; // light: the page held as many rows as it asked for, so more may follow
	std::vector<std::string> changed_ids;   // the ids of the changed entries: what is kept about them elsewhere (Real-Debrid's file lists) is old
	bool different() const { return added != 0 || changed != 0 || removed != 0; }
};
enum class LightStep { Merged, Again, Failed };

// "Updated just now", "Updated 3 min ago", "Updated 2 hours ago"; empty for an age that is not known (negative)
std::string updated_text(int64_t age_ms);

struct SourceList {
	Source source = Source::Torrents;
	std::vector<Entry> items;   // every entry loaded, in the provider's order, without repeats
	int page = 0;               // the last page that arrived (Real-Debrid)
	int64_t total = kUnknown;   // Real-Debrid: the provider's total
	bool started = false;       // a load was begun at least once since the list was empty
	bool loaded = false;        // an answer has arrived at least once
	bool loading = false;
	bool complete = false;      // nothing is left to load
	bool capped = false;        // the hub stopped asking at kMaxItems with pages left (it logged that)
	int pages = 0;              // pages that arrived since the last fresh load
	std::string error;          // the latest failure, empty when the last load worked
	uint32_t version = 0;       // grows with every load: an answer for an older one is dropped

	explicit SourceList(Source s = Source::Torrents) : source(s), size_(page_size(s)) {}

	// Would a load do anything? (web: the early returns of loadSource) A fresh load replaces one that is in flight.
	bool wants(bool fresh, bool more) const;
	// Starts a load: `fresh` asks the provider again, `more` loads the next page (after the last one that arrived, so
	// it also resumes a chain that stopped on a failed page). Marks the list as loading and bumps the version, which
	// drops the answer of a load that was in flight; nullopt when there is nothing to do.
	std::optional<Request> begin(bool fresh, bool more);
	// The answer to the load with this version. False (and nothing changes) when it is out of date.
	bool finish(uint32_t version, const Reply &reply);
	uint32_t current_version() const { return version; }
	// Items a page asks for now: the full page, or less after one came back too large (until the next fresh load).
	int page_asked() const { return size_; }
	// The page in flight came back too large and there is room to ask for less: retry() makes the same request at half the size.
	bool retrying() const { return retrying_; }
	std::optional<Request> retry();

	// ---- staying current (the hub's refresh, library_hub.hpp) ----
	// Every page of this list's loads bypasses the service's cache (a whole reload in the background, whose pages must all be new)
	bool bypass_cache = false;
	// Is the list loaded in newest first order? What the source is known to do says so (newest_first()), and the entries themselves are
	// checked: a list whose dates are mostly in order passes, one that is not does not. With fewer than kOrderSample pairs of dated
	// neighbours there is nothing to check (a handful of rows prove nothing), and newest_first() alone says.
	bool ordered_newest_first() const;
	// A light refresh of a loaded list (nothing loading): the request for its first page (second false) or, when the whole first page was
	// new, the page after it. Always bypasses the service's cache. The list is not marked as loading and `error` is not touched: a light
	// refresh is invisible, and a failed one leaves everything as it was. nullopt: not loaded, loading, or a source that is read whole.
	std::optional<Request> light_begin(bool second);
	// The answer to it. Merged: new entries come first in the page's order, held ones are updated in place (whatever else is in the list
	// stays), `out` says what changed. Again: the page was too large, light_retry() asks for it smaller. Failed: nothing changed.
	LightStep light_finish(const Reply &reply, bool second, Refreshed &out);
	std::optional<Request> light_retry(bool second) const { return light_request(second); }
	// A list read whole in the background (a list of its own, never shown) takes the place of this one: what is new, changed or gone is
	// counted in `out`, and nothing is touched when the two are the same.
	Refreshed adopt(SourceList &&fresh);

private:
	Request light_request(bool second) const;
	Request make_request() const;
	int size_ = 0;           // items a page asks for
	size_t offset_ = 0;      // rows the provider's pages have covered, in its own numbering (where the next page starts)
	size_t at_ = 0;          // where the request in flight starts
	bool fresh_ = false;     // the request in flight bypasses the service's cache
	bool retrying_ = false;
	std::unordered_map<std::string, size_t> index_;   // key -> place in `items`, kept across pages so a page costs its own rows, not the whole list
	bool more_ = false;
	bool restart_ = false;   // the last fresh load failed: what is held is from before it, so the next load starts again
	int light_size_ = 0;     // items a light refresh's page asks for: size_ when it began, halved when a page came back too large
	size_t light_next_ = 0;  // where the page after the first one starts: the size the first page was asked at
};

// ---------- Premiumize download groups (web: Library.collectGroup, mergePremiumize) ----------

// What a Premiumize container holds, flattened: provider-side folders only package the download.
struct GroupInfo {
	std::vector<FileEntry> files;             // sorted by relative path
	int count = 0;
	int64_t total = kUnknown;                 // kUnknown when any file's size is
	std::vector<std::string> container_ids;   // every folder read, so a transfer pointing at one is not shown twice
};

// Reads a group one folder at a time, depth first. The owner asks next() for the folder to read, reads it, and
// hands the answer to accept(); at most one read per group is out at a time. Two groups may read at once.
class GroupCollector {
public:
	enum class State { Working, Done, Failed };
	struct Limits {
		size_t max_folders = 2048;
		size_t max_files = 50000;
	};

	explicit GroupCollector(std::string root);
	GroupCollector(std::string root, Limits limits);

	State state() const { return state_; }
	// The folder to read next; false when a read is out already or the collection ended
	bool next(std::string &folder_id);
	// The answer for the folder next() gave: {files: [...], folders: [...]}
	void accept(const json::Value &reply);
	// The read failed
	void fail(const std::string &message);

	const GroupInfo &info() const { return info_; }
	const std::string &error() const { return error_; }

private:
	struct Pending {
		std::string id;
		std::string prefix;
	};
	void finish();

	Limits limits_;
	State state_ = State::Working;
	std::vector<Pending> pending_;
	std::vector<std::string> seen_;
	std::vector<FileEntry> files_;
	std::vector<std::string> file_ids_;
	Pending current_;
	bool reading_ = false;
	GroupInfo info_;
	std::string error_;
};

// The Premiumize cloud's entries and its transfers as one list: a transfer whose result is already in the cloud
// (the same file id, a file of a listed group, or a read folder) and is finished is left out (web: mergePremiumize).
// `groups` holds each container's GroupInfo by id where it is known.
struct GroupLookup {
	virtual ~GroupLookup() = default;
	virtual const GroupInfo *group(const std::string &id) const = 0;
};
std::vector<const Entry *> merge_premiumize(const std::vector<Entry> &cloud, const std::vector<Entry> &transfers, const GroupLookup &groups);

// ---------- what the details panel shows ----------

// An entry's files as the details panel lists them
struct Inventory {
	bool known = false;               // the files are there (a Premiumize group may still be loading)
	bool loading = false;
	std::string error;
	std::vector<FileEntry> files;
	std::vector<std::string> links;   // Real-Debrid links that could not be paired with a file
	bool paired = true;               // Real-Debrid: each file has its own link
	int64_t total = kUnknown;
	std::string top;                  // Real-Debrid: the torrent's folder name
};

// The files an entry carries itself: TorBox's list, a Premiumize file, a Real-Debrid history link. Not known (yet)
// for Real-Debrid torrents and Premiumize groups, whose files are read separately.
Inventory inventory_of(const Entry &e);
// Real-Debrid's GET rd/info as an inventory (web: rdInfo and the rows of renderRdTorrent)
Inventory inventory_from_rd_info(const json::Value &reply);
// AllDebrid's GET ad/files as an inventory: for a torrent whose files the list did not carry
Inventory inventory_from_ad_files(const json::Value &reply);
// A Premiumize group as an inventory
Inventory inventory_from_group(const GroupInfo &info);

// ---------- downloads ----------

// What pressing a download button will do, for the confirmation: where, how much, how many.
struct Plan {
	enum class Kind { Download, Install } kind = Kind::Download;
	bool ok = false;
	std::string why;                  // when !ok: what is missing, in plain words
	std::string title;                // the entry or file the confirmation names
	std::vector<DownloadSpec> jobs;   // Download: one per file (folder is filled in when it starts)
	std::vector<InstallSpec> installs;   // Install: one per package
	int files = 0;
	int64_t size = kUnknown;          // the sum when every file's size is known
	bool zip = false;
};

// Download every file of an entry, keeping its folders (web: queue(files.map(fileJob(f, true))), rdJobs(info,
// info.files, true), group.files.map(pmGroupJob)). "Never queue an incomplete list as Download all": when the
// files are not all known the plan is not ok.
Plan plan_download_all(const Entry &e, const Inventory &inv);
// One file, into the download folder itself
Plan plan_image_file(const Entry &e, const Inventory &inv, size_t index);
Plan plan_download_file(const Entry &e, const Inventory &inv, size_t index);
// Real-Debrid: one of the links that came without file names
Plan plan_download_link(const Entry &e, const Inventory &inv, size_t index);
// TorBox: the whole item as one ZIP
Plan plan_zip(const Entry &e);
// Installs a .pkg file of the entry straight from its link (web: installButton specs)
Plan plan_install_file(const Entry &e, const Inventory &inv, size_t index);
// A single-link Real-Debrid torrent whose name is a .pkg
Plan plan_install_link(const Entry &e, const Inventory &inv, size_t index);
// Every file of the entry; not ok unless each of them is a package
Plan plan_install_all(const Entry &e, const Inventory &inv);

// The buttons of an entry's details, in order. A package is installed first of all; downloading it is the second choice.
struct ActSpec {
	enum class What { Retry, DownloadAll, Zip, Download, Install, InstallAll, InstallImage } what = What::DownloadAll;
	std::string label;
	bool primary = false;
	bool enabled = true;
};
std::vector<ActSpec> library_actions(const Entry &e, const Inventory &inv);

// ---------- queuing (web: queue) ----------

// Runs a plan against the service one request at a time: a space check when the size is known, then each
// download in turn, stopping at the first one that does not fit. The owner sends next() and gives the answer back
// to accept(). The folder is the service's default folder.
//
// A run that stops because the folder cannot hold what is left is `blocked()`: it does not give up, it asks the service where
// else it would go (the other drives, counted the same way) and ends with that answer, so the owner can offer a drive (offer())
// and queue the rest() there with another run.
class QueueRun {
public:
	QueueRun(std::vector<DownloadSpec> jobs, std::string folder);

	// The request to send now; nullopt while waiting for an answer or when finished
	std::optional<Request> next();
	void accept(const Reply &reply);
	bool done() const { return phase_ == Phase::Done; }

	int queued() const { return queued_; }
	int total() const { return static_cast<int>(jobs_.size()); }
	// What to tell the user once done, in plain words, and whether it went well
	std::string message() const;
	bool succeeded() const { return done() && queued_ > 0 && why_.empty() && last_.empty(); }
	bool partial() const { return done() && queued_ > 0 && (!why_.empty() || !last_.empty()); }
	bool no_space() const { return !why_.empty(); }

	// The folder did not have the room (before the first download or on one of them): what could not be queued, and what to offer
	bool blocked() const { return done() && blocked_; }
	std::vector<DownloadSpec> rest() const { return std::vector<DownloadSpec>(jobs_.begin() + static_cast<std::ptrdiff_t>(at_), jobs_.end()); }
	const std::string &folder() const { return folder_; }
	SpaceOffer offer() const { return make_offer(answer_, folder_, refusal_); }

private:
	enum class Phase { Space, Post, Where, Wait, Done };
	// The request for the room the jobs from `from` on need: the folder's own answer, and (drives) the other drives'
	Request space_request(size_t from, bool drives) const;
	std::vector<DownloadSpec> jobs_;
	std::string folder_;
	Phase phase_ = Phase::Space;
	Phase waiting_for_ = Phase::Space;
	size_t at_ = 0;
	int queued_ = 0;
	std::string last_, why_, refusal_;
	bool blocked_ = false;
	SpaceAnswer answer_;
};

// ---------- installing ----------

// Installs packages straight from their links, one request at a time like QueueRun: first every package is checked (what it is,
// what the player must be asked, why it cannot go), then it stops for the player, and after go() the packages that may go are
// added, each with the questions the player accepted. A game goes before its updates and DLC, and an update whose game is in the
// same run is not refused for want of it. A service or an installer that is not there stops the run; retry() goes on from there.
class InstallRun {
public:
	explicit InstallRun(std::vector<InstallSpec> specs);

	std::optional<Request> next();   // the request to send now; nullopt while waiting for an answer, for the player, or when finished
	void accept(const Reply &reply);
	void go();                       // the player said yes
	void retry();                    // after stopped()

	bool checking() const { return phase_ == Phase::Check; }
	bool ready() const { return phase_ == Phase::Ask && !order_.empty(); }   // something can be installed: the player may say yes
	bool asks() const;   // ready, and saying yes answers a question: the dialog then starts on the safe button
	bool adding() const { return phase_ == Phase::Add; }
	bool done() const { return phase_ == Phase::Done; }
	bool stopped() const { return done() && !stop_.empty(); }
	bool no_helper() const { return stopped() && no_helper_; }   // the PS5 side of installing is missing: a download still works
	bool succeeded() const { return done() && stop_.empty() && added_ == total(); }
	bool partial() const { return done() && added_ > 0 && !succeeded(); }

	int total() const { return static_cast<int>(items_.size()); }
	// Questions and refusals in plain words; with several packages each starts with the package's name
	std::vector<std::string> notes() const;
	std::string result() const;      // what to say once done

private:
	enum class Phase { Check, Ask, Add, Done };
	struct Item {
		InstallSpec spec;
		std::string kind, title_id;            // what the check said it is
		std::vector<std::string> questions;
		std::string refused, refused_code;     // why it cannot go
	};
	void checked();   // every package has been looked at: which go, and in what order
	std::vector<Item> items_;
	std::vector<size_t> order_;
	Phase phase_ = Phase::Check;
	bool waiting_ = false;
	size_t at_ = 0;       // Check: in items_; Add: in order_
	int added_ = 0;
	std::string stop_, last_;
	bool no_helper_ = false;
	bool stopped_checking_ = false;
};

} // namespace dm::lib
