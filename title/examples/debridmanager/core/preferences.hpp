// The title's own preferences, kept in its own save data (never in /data/debrid-manager, which belongs to the service):
// Reduce motion, the services signed in to, and the library's last provider, sort order and quick filters.
//
// The file is JSON at /data/shelf6-manager-title/preferences.json on the console (kPreferencesPath: the title's own folder,
// made on the first write, outside the install folder a title update replaces), written atomically: a temporary file in the
// same folder, flushed, then renamed over the real one, so a power cut leaves the old file or the new one, never half
// of one. Loading never fails: a missing, unreadable or corrupt file gives the defaults; one field that is wrong gives
// that field's default and keeps the others.
//
//   {"version":1,"reduce_motion":false,"last_seen_version":"2.2.0","services":["torbox"],"library":{"provider":"torbox","sort":"date-desc","quick":["ps5","pkg"]}}
#pragma once

#include "library.hpp"
#include "shell_model.hpp"

#include <optional>
#include <string>
#include <vector>

namespace dm {

inline constexpr int kPreferencesVersion = 1;

struct Preferences {
	bool reduce_motion = false;
	SectionId provider = SectionId::TorBox;   // the provider section the library was last open on
	lib::Sort sort = lib::Sort::DateDesc;
	lib::QuickSet quick;
	// The title version What's new was last shown for ("" on a first run). A title update starts the next run with a newer
	// version than this one, which is the cue to show What's new once and store the new version here.
	std::string last_seen_version;
	// The services that were signed in to when the app last knew: the list on the left shows them until the service answers. Left out
	// of the file while that is not known (a first run, a file of a version before 2.2.0).
	std::optional<std::vector<SectionId>> services;

	// Live search: Cached only and the last explicitly selected provider ID. An empty ID inherits the library.
	bool browse_enabled = false;
	bool search_cached_only = true;
	std::string search_provider;
	// The title's language: "en", "cs", or "" to follow the console's (core/i18n.hpp). Left out of the file while "".
	std::vector<std::string> watch;
	bool watching(const std::string &key) const;
	bool toggle_watch(const std::string &key);
	std::string language;

	bool operator==(const Preferences &o) const {
		if (reduce_motion != o.reduce_motion || provider != o.provider || sort != o.sort || last_seen_version != o.last_seen_version ||
		    browse_enabled != o.browse_enabled || services != o.services || search_cached_only != o.search_cached_only || search_provider != o.search_provider ||
		    watch != o.watch || language != o.language)
			return false;
		for (int i = 0; i < lib::kQuickCount; i++)
			if (quick.on[i] != o.quick.on[i])
				return false;
		return true;
	}
	bool operator!=(const Preferences &o) const { return !(*this == o); }
};

// Is What's new due? The title was updated since it was last shown: a stored version that is older than this title's own. Nothing
// stored (a first run), the same version or a newer stored one (a downgrade) is not an update: the version is only stored.
bool whats_new_due(const std::string &last_seen_version, const std::string &title_version);

std::string serialise_preferences(const Preferences &p);

struct PreferencesParse {
	Preferences value;
	bool ok = false;        // the text was a preferences document (false: defaults were used for all of it)
	std::string note;       // what was wrong, for the log
};
PreferencesParse parse_preferences(const std::string &text);

// Stable names (also the web page's for the sort): "name-asc" "name-desc" "size-desc" "size-asc" "date-desc" "date-asc"
const char *sort_id(lib::Sort sort);
bool sort_from_id(const std::string &id, lib::Sort &sort);
const char *quick_id(lib::Quick q);   // "ps4" "ps5" "fpkg" "pkg" "ppsa"

// Where the title keeps its own preferences on the console. This is the title's own folder, made on the first write: never
// the service's /data/debrid-manager (the service does not read it), and not the title's install folder, which a title update
// replaces by renaming whole directories (staged -> live, live -> previous).
inline constexpr const char *kTitleDataFolder = "/data/shelf6-manager-title";
inline constexpr const char *kPreferencesPath = "/data/shelf6-manager-title/preferences.json";

// The file. An empty path keeps nothing (the Mac preview): load gives the defaults and save does nothing.
class PreferencesFile {
public:
	explicit PreferencesFile(std::string path = std::string()) : path_(std::move(path)) {}
	const std::string &path() const { return path_; }
	bool persistent() const { return !path_.empty(); }
	PreferencesParse load() const;
	// Returns "" or a short error text
	std::string save(const Preferences &p) const;

private:
	std::string path_;
};

// Writes `data` to `path` atomically (temporary file beside it, fsync, rename). Returns "" or an error text. The folder is
// made when it is missing (one level). The permissive modes the template's save files use (the folder 0777, the file 0666).
std::string write_file_atomic(const std::string &path, const std::string &data, bool allow_replace_fallback = true);
// The whole file, up to max_bytes; false when it cannot be read
bool read_whole_file(const std::string &path, std::string &out, size_t max_bytes = 1 << 20);

// Decides when to write: a change must hold still for kSettleSeconds before it is saved (a stepper held down is one write),
// and nothing is written while nothing changed. `now` is the title's current preferences, once a frame.
class PreferencesKeeper {
public:
	static constexpr double kSettleSeconds = 0.6;

	PreferencesKeeper(PreferencesFile file, Preferences loaded) : file_(std::move(file)), saved_(loaded), seen_(loaded) {}

	// Returns true when a write was made this call (the error, if any, in last_error())
	bool update(double dt, const Preferences &now);
	// Writes at once when something is unsaved (on leaving)
	void flush(const Preferences &now);
	int writes() const { return writes_; }
	const std::string &last_error() const { return error_; }
	// True once a failed write has been logged. A folder that cannot be made or written is logged once; the preferences go on
	// living in memory for this run and every later change tries the write again, quietly.
	bool reported() const { return reported_; }
	const Preferences &saved() const { return saved_; }

private:
	void write(const Preferences &now);
	PreferencesFile file_;
	Preferences saved_;      // what the file holds (as far as we know)
	Preferences seen_;       // what it was last frame
	double quiet_ = 0.0;     // seconds `seen_` has been the same, while different from saved_
	int writes_ = 0;
	bool reported_ = false;
	std::string error_;
};

} // namespace dm
