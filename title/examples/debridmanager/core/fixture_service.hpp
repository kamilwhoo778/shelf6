// A stand-in for the service's provider routes, answering from JSON files in title/tests/fixtures/. The host
// tests and the Mac preview's scenes hand it to FixedSource::respond(). Not compiled into the console build
// (nothing there includes it). The files are shaped like the real answers (src/api.c, src/premiumize.c,
// src/realdebrid.c) and hold no real account data.
//
//   list?kind=torrents|webdl|usenet  -> torbox-<kind>.json  (torbox-torrents.json, torbox-webdl.json, torbox-usenet.json)
//   rd/torrents?page=N               -> rd-torrents.json (N = 1) or rd-torrents-N.json
//   rd/downloads?page=N              -> rd-downloads.json (N = 1) or rd-downloads-N.json
//   rd/info?id=X                     -> rd-info-X.json
//   ad/magnets?page=N, ad/links?page=N, ad/files?id=X -> ad-magnets.json, ad-links.json (as Real-Debrid's), ad-files-X.json
//   pm/folder                        -> pm-root.json;  pm/folder?id=X -> pm-folder-X.json
//   pm/transfers                     -> pm-transfers.json
//   settings -> settings.json, space?... -> space.json, POST download / install -> {"ok":true}
//   (Task 8) signin?provider= -> signin-idle.json, POST signin -> signin-waiting.json, update[?fresh=1] -> update-current.json,
//   POST update -> update-started.json, POST settings -> settings.json, dirs?path=/a/b -> dirs-a_b.json (the path with / as _),
//   dirs (no path) -> dirs-data.json, POST mkdir -> {"ok":true}
//   (Task 10b) installs -> installs-ready.json, installs/destinations -> installs-destinations.json,
//   installs/icon?path=/a/b/Name -> icon-Name.png, installs/art?path=/a/b/Name&kind=pic1 -> art-Name-pic1.png (binary answers;
//   a missing file is a 404), POST installs/* -> {"ok":true}
//
// Overrides, checked first: fail(prefix, text) answers a route with an error; hold(prefix) never answers;
// slow(prefix, seconds) delays the answer; generate(prefix, fn) answers with what fn makes of the request (a library of
// many pages); too_large(prefix, max_limit, from) answers "too large" to a page of more than max_limit items that starts at
// row `from` or later (a library of big packs); a missing file is a 404 ("not logged in" for a provider route).
#pragma once

#include "source.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace dm {

class FixtureService {
public:
	explicit FixtureService(std::string dir) : dir_(std::move(dir)) {}

	FixtureService &fail(std::string prefix, std::string error, int status = 502) {
		rules_.push_back({std::move(prefix), Rule::Fail, status, std::move(error), 0.0});
		return *this;
	}
	FixtureService &hold(std::string prefix) {
		rules_.push_back({std::move(prefix), Rule::Hold, 0, std::string(), 0.0});
		return *this;
	}
	FixtureService &slow(std::string prefix, double seconds) {
		rules_.push_back({std::move(prefix), Rule::Slow, 0, std::string(), seconds});
		return *this;
	}
	// Answers the route `path` (exactly, query included) from this fixture file: installs -> "installs-progress.json"
	FixtureService &file(std::string path, std::string name) {
		rules_.push_back({std::move(path), Rule::File, 200, std::move(name), 0.0});
		return *this;
	}
	// Answers with the JSON `make` builds for the request, after fail, hold, slow, file and body have had their say (a delay still
	// applies); `make` returns an empty string for a 404
	FixtureService &generate(std::string prefix, std::function<std::string(const Request &)> make, int status = 200) {
		Rule rule{std::move(prefix), Rule::Gen, status, std::string(), 0.0, std::move(make)};
		rules_.push_back(std::move(rule));
		return *this;
	}
	// A page of more than `max_limit` items (limit=, as TorBox and Real-Debrid are asked) that starts at row `from` or later is
	// answered as bigger than the title reads; smaller pages go on to the other rules
	FixtureService &too_large(std::string prefix, int max_limit, int from = 0) {
		Rule rule{std::move(prefix), Rule::Big, max_limit, std::string(), 0.0};
		rule.from = from;
		rules_.push_back(std::move(rule));
		return *this;
	}
	// Takes back the rules made for exactly this prefix (a failure that is over)
	FixtureService &forget(const std::string &prefix) {
		rules_.erase(std::remove_if(rules_.begin(), rules_.end(), [&](const Rule &r) { return r.prefix == prefix; }), rules_.end());
		return *this;
	}
	// Answers with this body instead of a file
	FixtureService &body(std::string prefix, std::string json, int status = 200) {
		rules_.push_back({std::move(prefix), Rule::Body, status, std::move(json), 0.0});
		return *this;
	}

	std::optional<FixedSource::Answer> operator()(const Request &request) {
		requests.push_back(request);
		double delay = 0.0;
		for (const Rule &rule : rules_) {
			if (rule.kind == Rule::File ? request.path != rule.prefix : request.path.compare(0, rule.prefix.size(), rule.prefix) != 0)
				continue;
			switch (rule.kind) {
			case Rule::File: {
				const std::string text = read(rule.text);
				return answer(text.empty() ? 404 : 200, text.empty() ? "{\"ok\":false,\"error\":\"unknown API call\"}" : text, delay);
			}
			case Rule::Hold: return std::nullopt;
			case Rule::Slow: delay = rule.seconds; break;
			case Rule::Fail: return answer(rule.status, "{\"ok\":false,\"error\":" + json::quote(rule.text) + "}", delay);
			case Rule::Body: return answer(rule.status, rule.text, delay);
			case Rule::Big: {
				const std::string limit = query(request.path, "limit");
				const int items = limit.empty() ? 0 : std::atoi(limit.c_str());
				if (items > rule.status && first_row(request.path) >= rule.from) {
					HttpResponse response;
					response.error = "The service's answer is too large";
					response.too_large = true;
					response.connected = true;
					FixedSource::Answer a;
					a.reply = interpret(response);
					a.delay = delay;
					return a;
				}
				break;
			}
			case Rule::Gen: break;   // after the others: a failure or a delay made for a page goes before the pages
			}
		}
		for (const Rule &rule : rules_)
			if (rule.kind == Rule::Gen && request.path.compare(0, rule.prefix.size(), rule.prefix) == 0) {
				const std::string text = rule.gen(request);
				return answer(text.empty() ? 404 : rule.status, text.empty() ? "{\"ok\":false,\"error\":\"unknown API call\"}" : text, delay);
			}
		if (request.binary)
			return binary(request, delay);
		if (request.post && request.path == "installs/delete") {
			bool asking = false;
			for (const auto &field : request.form)
				if (field.first == "preview")
					asking = true;
			if (asking)
				return answer(200, delete_preview(request), delay);
			return answer(202, "{\"ok\":true,\"deleting\":true,\"id\":0}", delay);
		}
		const std::string file = route(request);
		if (file.empty())
			return answer(200, "{\"ok\":true}", delay);
		const std::string text = read(file);
		if (text.empty())
			return answer(404, "{\"ok\":false,\"error\":\"unknown API call\"}", delay);
		return answer(200, text, delay);
	}

	std::vector<Request> requests; // every request seen, in order

private:
	struct Rule {
		std::string prefix;
		enum Kind { Fail, Hold, Slow, Body, File, Gen, Big } kind;
		int status;   // Big: the most items a page may ask for before it is too large
		std::string text;
		double seconds;
		std::function<std::string(const Request &)> gen = nullptr;
		int from = 0;   // Big: the row the pages start to be too large at
	};

	// What deleting the downloaded files of an Install item (path=) or of a download (job=) would take, made from installs-ready.json:
	// one file for a package, the folder's files for a game, the items of the download, and whether any is installed
	std::string delete_preview(const Request &request) const {
		std::string path;
		long job = 0;
		for (const auto &field : request.form) {
			if (field.first == "path")
				path = field.second;
			else if (field.first == "job")
				job = std::atol(field.second.c_str());
		}
		const json::ParseResult doc = json::parse(read("installs-ready.json"));
		long long bytes = 0, files = 0, items = 0;
		bool unpacked = false, installed = false;
		std::string name;
		if (doc.ok)
			for (const json::Value &item : doc.value["items"].items()) {
				if (job > 0 ? item.integer("job_id") != job : item.str("path") != path)
					continue;
				const bool folder = item.str("source_type") != "pkg";
				bytes += item.integer("size");
				files += folder ? 120 : 1;
				unpacked = unpacked || folder;
				installed = installed || item.str("state") == "installed" || item.flag("already_installed");
				items++;
				if (name.empty())
					name = item.str("name");
			}
		if (items == 0 && job > 0) {
			bytes = 12LL << 30;   // a download the Install list does not know: one archive's worth of files
			files = 1;
			name = "download";
		} else if (items == 0) {
			return "{\"ok\":false,\"error\":\"That is not on the list.\",\"code\":\"not_listed\"}";
		}
		return "{\"ok\":true,\"preview\":true,\"token\":\"fixture0123456789\",\"kind\":\"" + std::string(job > 0 ? "job" : "item") + "\",\"name\":" + json::quote(name) +
		       ",\"bytes\":" + std::to_string(bytes) + ",\"files\":" + std::to_string(files) + ",\"folders\":0,\"unpacked\":" + (unpacked ? "true" : "false") +
		       ",\"installed\":" + (installed ? "true" : "false") + ",\"paths\":[],\"path_count\":1,\"job_count\":1,\"item_count\":" + std::to_string(items) + "}";
	}

	// icon-<last part of the path>.png, art-<last part>-<kind>.png
	std::optional<FixedSource::Answer> binary(const Request &r, double delay) const {
		std::string path = decode(query(r.path, "path"));
		while (path.size() > 1 && path.back() == '/')
			path.pop_back();
		const size_t slash = path.find_last_of('/');
		const std::string last = slash == std::string::npos ? path : path.substr(slash + 1);
		const std::string file = r.path.compare(0, 13, "installs/art?") == 0 ? "art-" + last + "-" + decode(query(r.path, "kind")) + ".png" : "icon-" + last + ".png";
		const std::string bytes = read(file);
		FixedSource::Answer a;
		HttpResponse response;
		response.status = bytes.empty() ? 404 : 200;
		response.body = bytes;
		response.connected = true;
		a.reply = interpret_file(response);
		a.delay = delay;
		return a;
	}

	static std::optional<FixedSource::Answer> answer(int status, const std::string &body, double delay) {
		HttpResponse response;
		response.status = status;
		response.body = body;
		response.connected = true;
		FixedSource::Answer a;
		a.reply = interpret(response);
		a.delay = delay;
		return a;
	}

	std::string read(const std::string &name) const {
		std::ifstream file(dir_ + "/" + name, std::ios::binary);
		std::ostringstream text;
		text << file.rdbuf();
		return text.str();
	}

	// the first row a page request covers: offset= (TorBox), or (page - 1) * limit (Real-Debrid)
	static long first_row(const std::string &path) {
		const std::string offset = query(path, "offset"), page = query(path, "page"), limit = query(path, "limit");
		if (!offset.empty())
			return std::atol(offset.c_str());
		if (!page.empty() && !limit.empty())
			return (std::atol(page.c_str()) - 1) * std::atol(limit.c_str());
		return 0;
	}

	// the value of ?name= in a path, undecoded
	static std::string query(const std::string &path, const std::string &name) {
		const size_t q = path.find('?');
		if (q == std::string::npos)
			return std::string();
		const std::string key = name + "=";
		size_t at = q + 1;
		while (at < path.size()) {
			const size_t end = path.find('&', at);
			const std::string part = path.substr(at, end == std::string::npos ? std::string::npos : end - at);
			if (part.compare(0, key.size(), key) == 0)
				return part.substr(key.size());
			if (end == std::string::npos)
				break;
			at = end + 1;
		}
		return std::string();
	}

	// %XX escapes and + undone
	static std::string decode(const std::string &s) {
		std::string out;
		for (size_t i = 0; i < s.size(); i++) {
			if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
				out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
				i += 2;
			} else if (s[i] == '+') {
				out += ' ';
			} else {
				out += s[i];
			}
		}
		return out;
	}

	std::string route(const Request &r) const {
		const std::string &p = r.path;
		auto starts = [&](const char *prefix) { return p.compare(0, std::string(prefix).size(), prefix) == 0; };
		if (r.post) {
			if (starts("signin/cancel"))
				return std::string();
			if (starts("signin"))
				return "signin-waiting.json";
			if (starts("settings"))
				return "settings.json";
			if (starts("update"))
				return "update-started.json";
			return std::string();
		}
		if (starts("signin"))
			return "signin-idle.json";
		if (starts("update"))
			return "update-current.json";
		if (starts("dirs")) {
			std::string path = decode(query(p, "path"));
			while (path.size() > 1 && path.back() == '/')
				path.pop_back();
			if (path.empty())
				return "dirs-data.json";
			for (char &c : path)
				if (c == '/')
					c = '_';
			return "dirs-" + path.substr(1) + ".json";
		}
		if (starts("list?"))
			return "torbox-" + query(p, "kind") + ".json";
		if (starts("rd/torrents") || starts("rd/downloads")) {
			const std::string page = query(p, "page");
			const std::string base = starts("rd/torrents") ? "rd-torrents" : "rd-downloads";
			return page.empty() || page == "1" ? base + ".json" : base + "-" + page + ".json";
		}
		if (starts("rd/info"))
			return "rd-info-" + query(p, "id") + ".json";
		if (starts("ad/magnets") || starts("ad/links")) {
			const std::string page = query(p, "page");
			const std::string base = starts("ad/magnets") ? "ad-magnets" : "ad-links";
			return page.empty() || page == "1" ? base + ".json" : base + "-" + page + ".json";
		}
		if (starts("ad/files"))
			return "ad-files-" + query(p, "id") + ".json";
		if (starts("pm/folder")) {
			const std::string id = query(p, "id");
			return id.empty() ? "pm-root.json" : "pm-folder-" + id + ".json";
		}
		if (starts("pm/transfers"))
			return "pm-transfers.json";
		if (starts("installs/destinations"))
			return "installs-destinations.json";
		if (starts("installs"))
			return "installs-ready.json";
		if (starts("settings"))
			return "settings.json";
		if (starts("space"))
			return "space.json";
		return std::string();
	}

	std::string dir_;
	std::vector<Rule> rules_;
};

} // namespace dm
