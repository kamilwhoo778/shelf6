// Live game search, without a screen: one hit model for what GET search answers, reply parsing that tolerates
// unknown or missing fields, the quick filters shared with the library, and the order hits are shown in.
// No kit, no Vulkan and no network.
#pragma once

#include "client.hpp"
#include "json.hpp"
#include "library.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dm::search {

enum class Cache { Unknown, Cached, NotCached };

struct Hit {
	std::string hash;
	std::string title;
	std::string source;   // "knaben", "btdig"
	std::string origin;   // "RuTracker.org", "1337x", ...
	int64_t size = lib::kUnknown;
	int64_t seeders = lib::kUnknown;
	std::string date;     // ISO date or empty
	std::string details;  // details URL or empty
	std::string magnet;
	Cache cached = Cache::Unknown;
	bool checked = false;
	std::vector<std::string> files;
	std::string age_text; // BTDigg display age ("2 days"), display only
};

struct Reply {
	std::string query;
	std::string platform;
	std::string provider;
	bool cached_from_cache = false;
	int64_t generated_at = 0;
	bool stale = false;
	// per-source state by source name ("knaben", "btdig"); a missing "sources" object leaves this empty
	std::vector<std::pair<std::string, std::string>> sources;
	std::vector<Hit> hits;

	std::string source_state(const std::string &name) const {
		for (const auto &s : sources)
			if (s.first == name)
				return s.second;
		return std::string();
	}
};

// GET search's answer, tolerant of absent or unknown members
Reply parse_reply(const json::Value &value);

// Query substring against the title and returned file names, then the library quick filters over the same text
bool hit_matches(const Hit &hit, std::string_view query, const lib::QuickSet &quick);

// Is this result shown for what is typed and chosen now? All of them are once the indexes were asked for exactly that: they
// match in their own way (dots for spaces, names of files that are not listed here). While the player types on, the text narrows.
bool shown(const Hit &hit, std::string_view query, const lib::QuickSet &quick, std::string_view asked_query, std::string_view asked_platform);

// Query sent to the search indexes: the typed query plus the active quick filters as search terms.
std::string request_query(std::string_view query, const lib::QuickSet &quick);

// Platform parameter for GET search: "ps4" only for the empty PS4 catalogue (no query or other search terms).
std::string request_platform(std::string_view query, const lib::QuickSet &quick);

// Does this provider probe cache (TorBox, Premiumize)? Real-Debrid never does.
bool probeable(lib::Provider provider);

// Cached-only on: hides unchecked and uncached hits. Off: cached first, then uncached, each by seeders descending then title.
void arrange(std::vector<const Hit *> &hits, bool cached_only);

// Hashes that have no verdict yet (checked is false): what a fresh search asks the service to probe
std::vector<std::string> probe_hashes(const std::vector<Hit> &hits);

// Does choosing this result open its files? A service that already has it can say what is in it at once; anything else is only added to
// the player's cloud, where it has to download first.
bool opens(const Hit &hit, lib::Provider provider);

// What a result looks like on its card: an installable package, one other file, or a folder of them (or something that is not known)
enum class Shape { Package, File, Folder };
Shape shape_of(const Hit &hit);
// The kind of file a result is when it is one file ("7Z", "ZIP"), else empty
std::string extension(const Hit &hit);

// Is this hit an installable package (.pkg file among its files, or a .pkg title)?
bool installable(const Hit &hit);

// "Game name.pkg"-style files listed for a hit
std::string hit_text(const Hit &hit);

} // namespace dm::search
