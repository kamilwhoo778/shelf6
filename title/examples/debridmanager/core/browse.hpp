// Browse's local catalog. Host support and authenticated torrent cache hits are separate.
#pragma once

#include "library.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>

namespace dm::browse {

constexpr int torbox = 1, premiumize = 2;
inline int bit(lib::Provider p) {
	return p == lib::Provider::TorBox ? torbox : p == lib::Provider::Premiumize ? premiumize : 0;
}

// Index order is the order of the tabs. There is always exactly one selected platform.
enum class Platform { PS5, PS4, PS3, PS2, PSVR, PSVR2 };
inline constexpr std::array platforms{"PS5", "PS4", "PS3", "PS2", "PSVR", "PSVR2"};
inline constexpr Platform default_platform = Platform::PS5;
inline const char *label(Platform p) { return platforms[static_cast<size_t>(p)]; }

constexpr int real_debrid = 4, all_debrid = 8;
inline int service_bit(lib::Provider p) {
	return p == lib::Provider::RealDebrid ? real_debrid : p == lib::Provider::AllDebrid ? all_debrid : bit(p);
}
inline std::string services(int mask, bool short_names = false) {
	std::string out;
	for (auto p : {lib::Provider::TorBox, lib::Provider::Premiumize, lib::Provider::RealDebrid, lib::Provider::AllDebrid}) {
		if (!(mask & service_bit(p))) continue;
		if (!out.empty()) out += short_names ? " " : ", ";
		constexpr const char *names[] = {"TB", "RD", "PM", "AD"};
		out += short_names ? names[static_cast<int>(p)] : lib::provider_title(p);
	}
	return out;
}

inline unsigned platform_bit(Platform p) { return 1u << static_cast<unsigned>(p); }
inline unsigned platform_tags(std::string_view tags) {
	unsigned out = 0;
	while (!tags.empty()) {
		const auto end = tags.find(';');
		auto tag = tags.substr(0, end);
		while (!tag.empty() && tag.front() == ' ') tag.remove_prefix(1);
		while (!tag.empty() && tag.back() == ' ') tag.remove_suffix(1);
		for (size_t i = 0; i < platforms.size(); ++i)
			if (tag == platforms[i]) out |= 1u << i;
		if (end == tags.npos) break;
		tags.remove_prefix(end + 1);
	}
	return out;
}

// A manual check is always allowed after the automatic checks. It reuses
// the server's item ID, so a long processing phase never creates duplicates.
struct WebDownload {
	std::string id;
	int polls = 0;
	int64_t next = 0;
	bool processing = false, opened = false, checking = false;
	bool due(int64_t now) const { return !opened && !checking && polls < 3 && now >= next; }
	void begin() { checking = true; ++polls; }
	void finish(int64_t now, bool preparing) {
		checking = false;
		processing = preparing;
		next = now + (polls == 1 ? 3000 : 8000);
	}
};

struct Release {
	Platform platform = default_platform;
	unsigned tags = 0;
	bool on(Platform p) const { return platform == p || (tags & platform_bit(p)); }
	std::string host, link_id, title_id, version, format, link_name, package_key, hoster_key;
	std::vector<std::string> links;
	int supported = 0;
	bool gfs() const { return !links.empty(); }
	std::string key(size_t part = 0) const {
		return gfs() ? "gfs:" + link_id + ":" + std::to_string(part) : hash;
	}
	bool queued(lib::Provider p) const {
		return p == lib::Provider::TorBox || (p == lib::Provider::Premiumize && host == "gofile.io");
	}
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
	if (url.size() < 3 || url.size() > 32 || (!url.starts_with("co") && url.size() != 20) ||
	    url.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != url.npos) return {};
	return std::string(url);
}

// GFS supplies a destination per link. Only pass HTTPS links whose authority
// agrees with the declared domain. Never treat a package key as a torrent hash.
inline bool host_link(std::string_view url, std::string_view host) {
	if (!url.starts_with("https://") || url.size() > 2048 || host.empty() || host.size() > 253 ||
	    host.find('.') == host.npos || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != host.npos ||
	    host.starts_with('.') || host.ends_with('.') || host.find("..") != host.npos) return false;
	for (unsigned char ch : url) if (ch <= 32 || ch == 127 || ch == '\\') return false;
	url.remove_prefix(8);
	const auto slash = url.find('/');
	if (slash == url.npos || slash + 1 == url.size()) return false;
	auto authority = url.substr(0, slash);
	if (authority.starts_with("www.")) authority.remove_prefix(4);
	return authority == host;
}

inline std::string host_of(std::string_view link) {
	if (!link.starts_with("https://")) return {};
	link.remove_prefix(8);
	if (link.starts_with("www.")) link.remove_prefix(4);
	return std::string(link.substr(0, link.find('/')));
}

inline bool domain_in(std::string_view domains, std::string_view host) {
	while (!domains.empty()) {
		auto end = domains.find(';');
		auto domain = domains.substr(0, end);
		while (domain.starts_with(' ')) domain.remove_prefix(1);
		while (domain.ends_with(' ')) domain.remove_suffix(1);
		if (domain == host) return true;
		if (end == domains.npos) break;
		domains.remove_prefix(end + 1);
	}
	return false;
}

// download_url repeats the first part for older clients. Never queue it
// twice or treat a broken array as a complete single-file release.
inline bool gfs_parts(Release &r, const std::string &first, const std::string &urls, const std::string &count,
                      const std::string &multi, const std::string &domains) {
	if (!host_link(first, r.host)) return false;
	if (urls.empty()) {
		if ((!count.empty() && count != "1") || (!multi.empty() && multi != "0")) return false;
		r.links.push_back(first);
	} else {
		auto parts = json::parse(urls);
		if (!parts.ok || !parts.value.is_array() || !parts.value.size() || parts.value.size() > 256 ||
		    parts.value.at(0).as_string() != first || count != std::to_string(parts.value.size()) ||
		    multi != (parts.value.size() > 1 ? "1" : "0")) return false;
		for (const auto &part : parts.value.items()) {
			const auto &url = part.as_string();
			const auto host = host_of(url);
			if (!host_link(url, host) || (host != r.host && !domain_in(domains, host)) ||
			    std::find(r.links.begin(), r.links.end(), url) != r.links.end()) return false;
			r.links.push_back(url);
		}
	}
	for (const auto &url : r.links)
		if (host_of(url) == "mega.nz" && (url.find('#') == url.npos || url.ends_with('#'))) return false;
	return true;
}

// Legacy and transitional feeds carry one row per "Name pt.N". Require
// the same package, canonical host, base label and support flags, and a
// complete 1..N sequence. A mirror, add-on or ambiguous set stays separate.
inline void group_numbered(Catalog &rows) {
	using Group = std::tuple<Platform, std::string, std::string, std::string, int>;
	std::map<Group, std::vector<std::pair<int, size_t>>> groups;
	for (size_t i = 0; i < rows.size(); ++i) {
		const auto &r = rows[i];
		const auto pos = lib::lower(r.link_name).rfind(" pt.");
		if (r.links.size() != 1 || pos == std::string::npos || !pos || r.hoster_key.empty()) continue;
		int part = 0;
		const char *end = r.link_name.data() + r.link_name.size();
		auto number = std::from_chars(r.link_name.data() + pos + 4, end, part);
		if (number.ec != std::errc{} || number.ptr != end || part < 1) continue;
		groups[{r.platform, r.package_key, r.hoster_key, r.link_name.substr(0, pos), r.supported}].emplace_back(part, i);
	}
	for (auto &[key, parts] : groups) {
		if (parts.size() < 2) continue;
		std::sort(parts.begin(), parts.end());
		std::set<std::string_view> unique;
		bool complete = true;
		for (size_t i = 0; i < parts.size(); ++i)
			if (parts[i].first != int(i + 1) || !unique.insert(rows[parts[i].second].links.front()).second) complete = false;
		if (!complete) continue;
		auto &first = rows[parts.front().second];
		first.name = first.link_name = std::get<3>(key);
		for (size_t i = 1; i < parts.size(); ++i) {
			auto &row = rows[parts[i].second];
			first.links.push_back(std::move(row.links.front()));
			row.links.clear();
		}
	}
	rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto &r) { return r.links.empty(); }), rows.end());
}

// A row takes about 1 KB, so this is room for some 34,000 releases. The service passes on as much (CATALOG_MAX in src/api.c).
inline constexpr size_t kMaxCatalogBytes = 32u << 20;

inline Catalog parse_csv(std::string_view csv, bool gfs) {
	if (csv.size() > kMaxCatalogBytes || csv.find('\0') != csv.npos) return {};
	if (csv.starts_with("\xef\xbb\xbf")) csv.remove_prefix(3);
	std::vector<std::string> row;
	if (!record(csv, row)) return {};
	std::map<std::string, size_t, std::less<>> columns;
	for (size_t i = 0; i < row.size(); ++i)
		if (!columns.emplace(row[i], i).second) return {};
	if (gfs) {
		for (auto key : {"platform", "title", "title_id", "package_key", "link_id", "download_url", "raw_hostname",
		                 "supports_torbox", "supports_premiumize", "supports_real_debrid", "supports_all_debrid"})
			if (!columns.contains(key)) return {};
	} else {
		for (auto key : {"platform", "info_hash", "magnet_uri", "igdb_title", "igdb_id", "rutracker_title"})
			if (!columns.contains(key)) return {};
	}
	auto field = [&](const char *key) -> std::string {
		auto it = columns.find(key);
		return it == columns.end() ? "" : row[it->second];
	};
	// What IGDB says about a game, under the same column names in both feeds. GFS rows may leave out all of it.
	auto details = [&](Release &r) {
		r.year = field("igdb_release_year");
		r.description = field("igdb_description");
		r.publisher = field("igdb_publishers");
		r.modes = field("igdb_game_modes");
		r.date = field("igdb_release_date");
		r.studio = field("igdb_developers");
		r.genres = field("igdb_genres");
		r.cover = cover_id(field("igdb_poster_url"));
		const double score = std::strtod(field("igdb_rating").c_str(), nullptr);
		if (score > 0 && score <= 100) r.rating = static_cast<int>(std::round(score));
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
		auto size = field("size_bytes");
		std::from_chars(size.data(), size.data() + size.size(), r.bytes);
		if (gfs) {
			r.supported = (field("supports_torbox") == "1" ? torbox : 0) |
			              (field("supports_premiumize") == "1" ? premiumize : 0) |
			              (field("supports_real_debrid") == "1" ? real_debrid : 0) |
			              (field("supports_all_debrid") == "1" ? all_debrid : 0);
			r.title = field("title");
			r.title_id = field("title_id");
			r.link_id = field("link_id");
			r.host = lib::lower(field("raw_hostname"));
			r.package_key = field("package_key");
			r.hoster_key = field("hoster_key");
			if (!r.supported || r.title.empty() || r.title_id.empty() || r.link_id.empty() || r.package_key.empty() ||
			    !gfs_parts(r, field("download_url"), field("download_urls"), field("part_count"), field("is_multipart"),
			               field("hoster_domains")) || !seen.emplace(r.platform, r.link_id).second) continue;
			details(r);
			// Rows with the same ID are one game, so a placeholder such as 0 must not count as an ID.
			r.id = field("igdb_id");
			if (r.id.empty() || r.id.front() == '0' || r.id.find_first_not_of("0123456789") != r.id.npos)
				r.id = "gfs:" + r.title_id + ":" + lib::lower(r.title);
			r.version = field("version");
			r.format = field("catalog");
			r.link_name = field("link_name");
			r.name = r.link_name.empty() ? r.host : r.link_name;
			r.updated = field("validated_at").substr(0, 10);
			const auto poster = field("poster_url");
			if (r.cover.empty() && poster.size() <= 512 && (poster.starts_with("https://image.api.playstation.com/") ||
			    poster.starts_with("https://i128.fastpic.org/") || poster.starts_with("https://i129.fastpic.org/") ||
			    poster.starts_with("https://m.media-amazon.com/") || poster.starts_with("https://upload.wikimedia.org/")))
				r.cover = poster;
			r.searchable = lib::lower(r.title + " " + r.name + " " + r.host + " " + r.title_id + " " + r.format + " " + r.version +
			                          " " + field("igdb_title"));
			catalog.push_back(std::move(r));
			continue;
		}
		r.tags = platform_tags(field("platforms"));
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
		details(r);
		r.author = field("author");
		r.updated = field("updated_at").substr(0, 10);
		r.seeders = field("seeders");
		r.searchable = lib::lower(r.title + " " + r.name + " " + r.studio + " " + r.genres + " " + r.year);
		catalog.push_back(std::move(r));
	}
	if (gfs) group_numbered(catalog);
	return catalog;
}

inline Catalog parse(std::string_view csv) { return parse_csv(csv, false); }
inline Catalog parse_gfs(std::string_view csv) { return parse_csv(csv, true); }

// The torrent prefix stays in feed order for the positional cache API.
// A GFS row shares the IGDB data of the game its own IGDB ID names. Without an ID, only an unambiguous,
// exact title on the same platform can share it. Details that the row brings itself stay.
inline void append_gfs(Catalog &rows, Catalog links) {
	using Key = std::pair<Platform, std::string>;
	std::map<Key, size_t> titles;
	std::map<std::string, size_t> ids;
	const size_t end = rows.size();
	for (size_t i = 0; i < end; i++) {
		ids.emplace(rows[i].id, i);
		for (size_t k = 0; k < platforms.size(); k++) {
			auto p = static_cast<Platform>(k);
			if (!rows[i].on(p)) continue;
			auto [it, fresh] = titles.emplace(Key{p, lib::lower(rows[i].title)}, i);
			if (!fresh && it->second < end && rows[it->second].id != rows[i].id) it->second = end;
		}
	}
	rows.reserve(rows.size() + links.size());
	for (auto &r : links) {
		size_t match = end;
		if (!r.id.starts_with("gfs:")) {
			if (auto it = ids.find(r.id); it != ids.end()) match = it->second;
		} else if (auto it = titles.find({r.platform, lib::lower(r.title)}); it != titles.end()) {
			match = it->second;
		}
		if (match < end) {
			const auto &meta = rows[match];
			r.id = meta.id;
			for (auto part : {&Release::description, &Release::studio, &Release::genres, &Release::year, &Release::date,
			                  &Release::publisher, &Release::modes})
				if ((r.*part).empty()) r.*part = meta.*part;
			if (!r.rating) r.rating = meta.rating;
			if (!meta.cover.empty()) r.cover = meta.cover;
		}
		r.searchable += lib::lower(" " + r.studio + " " + r.genres + " " + r.year);
		rows.push_back(std::move(r));
	}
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

inline PlatformInfo platform_info(const Catalog &catalog, Platform platform, int connected = 0) {
	PlatformInfo info;
	std::set<std::string> tags;
	for (const auto &row : catalog) {
		if (!row.on(platform) || (row.gfs() && !(row.supported & connected))) continue;
		++info.releases;
		for (const auto &tag : genres(row))
			if (!tag.empty()) tags.insert(tag);
	}
	info.genres.assign(tags.begin(), tags.end());
	return info;
}

enum class Sort { Name, Newest, Rating };
// Values below gfs_only are the original authenticated cache masks.
constexpr int gfs_only = 16, torrents_only = 32;
inline int eligible(const Release &r, int connected, int required) {
	const int service = (required & gfs_only) ? required & 15 : 0;
	return r.supported & connected & (service ? service : 15);
}
struct Game {
	std::vector<size_t> releases;
	int cached = 0, supported = 0;
};
inline std::vector<Game> filter(const Catalog &catalog, Platform platform, int required, std::string_view query, const std::string &genre, Sort sort, int connected = 0) {
	std::vector<Game> games;
	std::map<std::string, size_t> by_id;
	const auto needle = lib::lower(query);
	for (size_t i = 0; i < catalog.size(); ++i) {
		const auto &r = catalog[i];
		// Filter before grouping. Ports often share an IGDB ID, but have different files and cache hits.
		if (!r.on(platform)) continue;
		if (r.gfs()) {
			if ((required && !(required & gfs_only)) || !eligible(r, connected, required)) continue;
		} else if ((required & gfs_only) || (required && required != torrents_only && !(r.cached & required))) continue;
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
		game.supported |= eligible(r, connected, required);
	}
	std::stable_sort(games.begin(), games.end(), [&](const Game &a, const Game &b) {
		const auto &x = catalog[a.releases.front()], &y = catalog[b.releases.front()];
		if (sort == Sort::Newest && x.year != y.year) return x.year > y.year;
		if (sort == Sort::Rating && x.rating != y.rating) return x.rating > y.rating;
		return x.title < y.title;
	});
	return games;
}

inline bool valid_batch(const json::Value &hits, size_t count) {
	if (!hits.is_array() || hits.size() != count) return false;
	for (const auto &hit : hits.items()) {
		if (!hit.is_array() && !hit.is_null()) return false;
		for (const auto &name : hit.items())
			if (!name.is_string()) return false;
	}
	return true;
}

inline bool apply_batch(Catalog &catalog, int provider, size_t start, size_t count, const json::Value &hits) {
	if ((provider != torbox && provider != premiumize) || start > catalog.size() || count > catalog.size() - start ||
	    !valid_batch(hits, count)) return false;
	for (size_t i = 0; i < count; ++i) if (catalog[start + i].gfs()) return false;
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
