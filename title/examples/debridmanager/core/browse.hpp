// Browse's local catalog. Availability comes exclusively from authenticated checks, never from CSV fields.
#pragma once

#include "library.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

namespace dm::browse {

constexpr int torbox = 1, premiumize = 2;
inline int bit(lib::Provider p) {
	return p == lib::Provider::TorBox ? torbox : p == lib::Provider::Premiumize ? premiumize : 0;
}

// Index order is the order of the tabs. There is always exactly one selected platform.
enum class Platform { PS5, PS4, PS3, PS2 };
inline constexpr std::array platforms{"PS5", "PS4", "PS3", "PS2"};
inline constexpr Platform default_platform = Platform::PS5;
inline const char *label(Platform p) { return platforms[static_cast<size_t>(p)]; }

struct Release {
	Platform platform = default_platform;
	std::string id, title, year, description, genres, studio, cover, name, hash, magnet, searchable;
	std::string author, updated, seeders, publisher, modes, date;
	int64_t bytes = 0;
	int rating = 0;
	int checked = 0, cached = 0;
	std::vector<std::string> files[2];
};
using Catalog = std::vector<Release>;

// RFC 4180, including embedded line breaks, doubled quotes, and a final record without CRLF.
inline bool record(std::string_view &csv, std::vector<std::string> &fields) {
	fields.clear();
	while (fields.size() < 128) {
		auto &s = fields.emplace_back();
		if (csv.starts_with('"')) {
			csv.remove_prefix(1);
			for (;;) {
				const size_t end = csv.find('"');
				if (end == csv.npos) return false;
				s.append(csv.substr(0, end));
				csv.remove_prefix(end + 1);
				if (!csv.starts_with('"')) break;
				s += '"';
				csv.remove_prefix(1);
			}
		} else {
			const auto end = csv.find_first_of(",\r\n");
			s = csv.substr(0, end);
			csv.remove_prefix(s.size());
			if (s.find('"') != s.npos) return false;
		}
		if (s.size() > 65536) return false;
		if (csv.empty()) return true;
		const char c = csv.front();
		csv.remove_prefix(1);
		if (c == '\r' && csv.starts_with('\n')) csv.remove_prefix(1);
		if (c == '\n' || c == '\r') return true;
		if (c != ',') return false;
	}
	return false;
}

inline std::string cover_id(std::string_view url) {
	if (!url.starts_with("https://images.igdb.com/igdb/image/upload/") || !url.ends_with(".jpg")) return {};
	url.remove_prefix(url.rfind('/') + 1);
	url.remove_suffix(4);
	if (url.size() < 3 || url.size() > 32 || !url.starts_with("co") ||
	    url.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != url.npos) return {};
	return std::string(url);
}

inline Catalog parse(std::string_view csv) {
	if (csv.size() > kMaxBodyBytes || csv.find('\0') != csv.npos) return {};
	if (csv.starts_with("\xef\xbb\xbf")) csv.remove_prefix(3);
	std::vector<std::string> row;
	if (!record(csv, row)) return {};
	std::map<std::string, size_t, std::less<>> columns;
	for (size_t i = 0; i < row.size(); ++i)
		if (!columns.emplace(row[i], i).second) return {};
	for (auto key : {"platform", "info_hash", "magnet_uri", "igdb_title", "igdb_id", "rutracker_title"})
		if (!columns.contains(key)) return {};
	auto field = [&](const char *key) -> std::string {
		auto it = columns.find(key);
		return it == columns.end() ? "" : row[it->second];
	};
	Catalog catalog;
	std::set<std::pair<Platform, std::string>> seen;
	while (!csv.empty()) {
		if (!record(csv, row)) return {};
		if (row.size() == 1 && row.front().empty()) continue;
		if (row.size() != columns.size()) return {};
		const auto platform = std::find(platforms.begin(), platforms.end(), field("platform"));
		if (platform == platforms.end()) continue;
		Release r;
		r.platform = static_cast<Platform>(platform - platforms.begin());
		r.hash = lib::lower(field("info_hash"));
		r.magnet = field("magnet_uri");
		const std::string prefix = "magnet:?xt=urn:btih:" + r.hash;
		if (r.hash.size() != 40 || r.hash.find_first_not_of("0123456789abcdef") != r.hash.npos ||
		    r.magnet.size() >= 1024 || r.magnet.find_first_of("\r\n\t ") != r.magnet.npos ||
		    lib::lower(r.magnet.substr(0, prefix.size())) != prefix ||
		    (r.magnet.size() > prefix.size() && r.magnet[prefix.size()] != '&') ||
		    lib::lower(r.magnet).find("&xt=") != r.magnet.npos) continue;
		r.name = field("rutracker_title");
		r.title = field("igdb_title");
		if (r.title.empty()) r.title = r.name;
		if (r.title.empty() || !seen.emplace(r.platform, r.hash).second) continue;
		r.id = field("igdb_id");
		if (r.id.empty()) r.id = r.hash;
		r.year = field("igdb_release_year");
		r.description = field("igdb_description");
		r.author = field("author");
		r.updated = field("updated_at").substr(0, 10);
		r.seeders = field("seeders");
		r.publisher = field("igdb_publishers");
		r.modes = field("igdb_game_modes");
		r.date = field("igdb_release_date");
		r.studio = field("igdb_developers");
		r.genres = field("igdb_genres");
		r.cover = cover_id(field("igdb_poster_url"));
		auto size = field("size_bytes");
		std::from_chars(size.data(), size.data() + size.size(), r.bytes);
		const double score = std::strtod(field("igdb_rating").c_str(), nullptr);
		if (score > 0 && score <= 100) r.rating = static_cast<int>(std::round(score));
		r.searchable = lib::lower(r.title + " " + r.name + " " + r.studio + " " + r.genres + " " + r.year);
		catalog.push_back(std::move(r));
	}
	return catalog;
}

inline std::vector<std::string> genres(const Release &r) {
	std::vector<std::string> out;
	size_t pos = 0;
	while (pos < r.genres.size()) {
		const auto end = r.genres.find(';', pos);
		out.push_back(r.genres.substr(pos, end - pos));
		if (end == r.genres.npos) break;
		pos = r.genres.find_first_not_of(' ', end + 1);
	}
	return out;
}

// The available genres depend on the platform, independent of the current search and cache verdicts.
struct PlatformInfo {
	size_t releases = 0;
	std::vector<std::string> genres;
};

inline PlatformInfo platform_info(const Catalog &catalog, Platform platform) {
	PlatformInfo info;
	std::set<std::string> tags;
	for (const auto &row : catalog) {
		if (row.platform != platform) continue;
		++info.releases;
		for (const auto &tag : genres(row))
			if (!tag.empty()) tags.insert(tag);
	}
	info.genres.assign(tags.begin(), tags.end());
	return info;
}

enum class Sort { Name, Newest, Rating };
struct Game {
	std::vector<size_t> releases;
	int cached = 0;
};
inline std::vector<Game> filter(const Catalog &catalog, Platform platform, int required, std::string_view query, const std::string &genre, Sort sort) {
	std::vector<Game> games;
	std::map<std::string, size_t> by_id;
	const auto needle = lib::lower(query);
	for (size_t i = 0; i < catalog.size(); ++i) {
		const auto &r = catalog[i];
		// Filter before grouping. Ports often share an IGDB ID, but have different files and cache hits.
		if (r.platform != platform || (required && !(r.cached & required))) continue;
		if (r.searchable.find(needle) == r.searchable.npos) continue;
		if (!genre.empty()) {
			auto tags = genres(r);
			if (std::find(tags.begin(), tags.end(), genre) == tags.end()) continue;
		}
		auto [it, fresh] = by_id.emplace(r.id, games.size());
		if (fresh) games.emplace_back();
		auto &game = games[it->second];
		game.releases.push_back(i);
		game.cached |= r.cached;
	}
	std::stable_sort(games.begin(), games.end(), [&](const Game &a, const Game &b) {
		const auto &x = catalog[a.releases.front()], &y = catalog[b.releases.front()];
		if (sort == Sort::Newest && x.year != y.year) return x.year > y.year;
		if (sort == Sort::Rating && x.rating != y.rating) return x.rating > y.rating;
		return x.title < y.title;
	});
	return games;
}

inline bool apply_batch(Catalog &catalog, int provider, size_t start, size_t count, const json::Value &hits) {
	if ((provider != torbox && provider != premiumize) || start > catalog.size() || count > catalog.size() - start ||
	    !hits.is_array() || hits.size() != count) return false;
	for (const auto &hit : hits.items()) {
		if (!hit.is_array() && !hit.is_null()) return false;
		for (const auto &name : hit.items())
			if (!name.is_string()) return false;
	}
	for (size_t i = 0; i < count; ++i) {
		auto &r = catalog[start + i];
		r.checked |= provider;
		r.cached = (r.cached & ~provider) | (hits.at(i).is_array() ? provider : 0);
		auto &files = r.files[provider == torbox ? 0 : 1];
		files.clear();
		for (const auto &file : hits.at(i).items()) files.push_back(file.as_string());
	}
	return true;
}

} // namespace dm::browse
