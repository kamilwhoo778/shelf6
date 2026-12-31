#include "preferences.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daemon.hpp"
#include "json.hpp"

namespace dm {

namespace {

const lib::Sort kSorts[] = {lib::Sort::NameAsc, lib::Sort::NameDesc, lib::Sort::SizeDesc, lib::Sort::SizeAsc, lib::Sort::DateDesc, lib::Sort::DateAsc};

// The folder and the ones above it that are missing, each with the template's mode (0777)
std::string make_folders(const std::string &dir) {
	struct stat st;
	if (stat(dir.c_str(), &st) == 0)
		return std::string();
	const size_t slash = dir.rfind('/');
	if (slash != std::string::npos && slash > 0) {
		const std::string error = make_folders(dir.substr(0, slash));
		if (!error.empty())
			return error;
	}
	if (mkdir(dir.c_str(), 0777) != 0 && errno != EEXIST)
		return "cannot make " + dir + ": " + std::strerror(errno);
	(void)chmod(dir.c_str(), 0777);
	return std::string();
}

} // namespace

const char *sort_id(lib::Sort sort) {
	switch (sort) {
	case lib::Sort::NameAsc: return "name-asc";
	case lib::Sort::NameDesc: return "name-desc";
	case lib::Sort::SizeDesc: return "size-desc";
	case lib::Sort::SizeAsc: return "size-asc";
	case lib::Sort::DateDesc: return "date-desc";
	case lib::Sort::DateAsc: return "date-asc";
	}
	return "date-desc";
}

bool sort_from_id(const std::string &id, lib::Sort &sort) {
	for (lib::Sort s : kSorts)
		if (id == sort_id(s)) {
			sort = s;
			return true;
		}
	return false;
}

const char *quick_id(lib::Quick q) {
	switch (q) {
	case lib::Quick::Ps4: return "ps4";
	case lib::Quick::Ps5: return "ps5";
	case lib::Quick::Fpkg: return "fpkg";
	case lib::Quick::Pkg: return "pkg";
	case lib::Quick::Ppsa: return "ppsa";
	}
	return "";
}

bool whats_new_due(const std::string &last_seen_version, const std::string &title_version) {
	return !last_seen_version.empty() && valid_version(last_seen_version) && valid_version(title_version) &&
	       compare_versions(title_version, last_seen_version) > 0;
}

bool Preferences::watching(const std::string &key) const {
	return std::find(watch.begin(), watch.end(), key) != watch.end();
}

bool Preferences::toggle_watch(const std::string &key) {
	auto i = std::find(watch.begin(), watch.end(), key);
	if (i != watch.end()) { watch.erase(i); return true; }
	// Keep the entire preferences file below the 64 KiB read limit, even with escaping.
	if (watch.size() >= 256 || key.empty() || json::quote(key).size() > 200) return false;
	watch.push_back(key);
	return true;
}

std::string serialise_preferences(const Preferences &p) {
	std::string watched;
	for (const auto &key : p.watch)
		watched += std::string(watched.empty() ? ",\"watch\":[" : ",") + json::quote(key);
	if (!watched.empty()) watched += "]";
	std::string services;
	if (p.services) {
		for (const SectionId id : *p.services)
			if (provider_id(id))
				services += std::string(services.empty() ? "" : ",") + json::quote(provider_id(id));
		services = ",\"services\":[" + services + "]";
	}
	std::string out = "{\"version\":" + std::to_string(kPreferencesVersion) + ",\"reduce_motion\":" + (p.reduce_motion ? "true" : "false") +
	                  ",\"last_seen_version\":" + json::quote(p.last_seen_version) + services + watched + ",\"library\":{\"provider\":" + json::quote(provider_id(p.provider) ? provider_id(p.provider) : "torbox") +
	                  ",\"sort\":" + json::quote(sort_id(p.sort)) + ",\"quick\":[";
	bool first = true;
	for (int i = 0; i < lib::kQuickCount; i++) {
		if (!p.quick.on[i])
			continue;
		out += std::string(first ? "" : ",") + json::quote(quick_id(static_cast<lib::Quick>(i)));
		first = false;
	}
	out += "]},\"searchCachedOnly\":" + std::string(p.search_cached_only ? "true" : "false") +
	       ",\"searchProvider\":" + json::quote(p.search_provider) + ",\"browseEnabled\":" + (p.browse_enabled ? "true" : "false") +
	       (p.language.empty() ? std::string() : ",\"language\":" + json::quote(p.language)) + "}\n";
	return out;
}

PreferencesParse parse_preferences(const std::string &text) {
	PreferencesParse r;
	const json::ParseResult doc = json::parse(text);
	if (!doc.ok || !doc.value.is_object()) {
		r.note = doc.ok ? "not an object" : doc.error;
		return r;
	}
	const json::Value &v = doc.value;
	if (v.integer("version", 0) != kPreferencesVersion) {
		r.note = "unknown version";
		return r;
	}
	r.ok = true;
	if (v["reduce_motion"].is_bool())
		r.value.reduce_motion = v["reduce_motion"].as_bool();
	else if (v.has("reduce_motion"))
		r.note += "reduce_motion ignored; ";
	if (v["last_seen_version"].is_string())
		r.value.last_seen_version = v["last_seen_version"].as_string();
	else if (v.has("last_seen_version"))
		r.note += "last_seen_version ignored; ";
	if (v["services"].is_array()) {
		bool named[kSectionCount] = {};
		for (const json::Value &s : v["services"].items()) {
			bool known = false;
			for (int i = 0; i < kSectionCount && s.is_string(); i++) {
				const char *id = provider_id(static_cast<SectionId>(i));
				if (id && s.as_string() == id)
					named[i] = known = true;
			}
			if (!known)
				r.note += "a service ignored; ";
		}
		r.value.services.emplace();
		for (int i = 0; i < kSectionCount; i++)
			if (named[i])
				r.value.services->push_back(static_cast<SectionId>(i));
	} else if (v.has("services")) {
		r.note += "services ignored; ";
	}
	const json::Value &lib_node = v["library"];
	const std::string provider = lib_node.str("provider");
	const std::string search_provider = v.str("searchProvider");
	bool known_search_provider = search_provider.empty();
	for (int i = 0; i < kSectionCount; i++) {
		const SectionId id = static_cast<SectionId>(i);
		const char *key = provider_id(id);
		if (!key)
			continue;
		if (provider == key)
			r.value.provider = id;
		if (search_provider == key)
			known_search_provider = true;
	}
	if (lib_node.has("provider") && provider_id(r.value.provider) != provider)
		r.note += "provider ignored; ";
	if (lib_node.has("sort") && !sort_from_id(lib_node.str("sort"), r.value.sort))
		r.note += "sort ignored; ";
	r.value.browse_enabled = v.flag("browseEnabled");
	if (v["searchCachedOnly"].is_bool())
		r.value.search_cached_only = v["searchCachedOnly"].as_bool();
	else if (v.has("searchCachedOnly"))
		r.note += "searchCachedOnly ignored; ";
	if (v.has("searchProvider")) {
		if (v["searchProvider"].is_string() && known_search_provider)
			r.value.search_provider = search_provider;
		else
			r.note += "searchProvider ignored; ";
	}
	if (v["watch"].is_array()) {
		for (const auto &key : v["watch"].items()) {
			if (key.is_string() && !r.value.watching(key.as_string()))
				r.value.toggle_watch(key.as_string());
			if (r.value.watch.size() == 256) break;
		}
	}
	if (v.has("language")) {
		const std::string language = v.str("language");
		if (language == "en" || language == "cs")
			r.value.language = language;
		else
			r.note += "language ignored; ";
	}
	for (const json::Value &q : lib_node["quick"].items()) {
		bool known = false;
		for (int i = 0; i < lib::kQuickCount; i++)
			if (q.is_string() && q.as_string() == quick_id(static_cast<lib::Quick>(i))) {
				r.value.quick.on[i] = true;
				known = true;
			}
		if (!known)
			r.note += "a quick filter ignored; ";
	}
	return r;
}

bool read_whole_file(const std::string &path, std::string &out, size_t max_bytes) {
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f)
		return false;
	out.clear();
	char buf[4096];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
		out.append(buf, n);
		if (out.size() > max_bytes) {
			std::fclose(f);
			out.clear();
			return false;
		}
	}
	const bool ok = !std::ferror(f);
	std::fclose(f);
	if (!ok)
		out.clear();
	return ok;
}

std::string write_file_atomic(const std::string &path, const std::string &data, bool allow_replace_fallback) {
	const size_t slash = path.rfind('/');
	if (slash != std::string::npos && slash > 0) {
		const std::string error = make_folders(path.substr(0, slash));
		if (!error.empty())
			return error;
	}
	const std::string tmp = path + ".tmp";
	const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (fd < 0)
		return "cannot write " + tmp + ": " + std::strerror(errno);
	size_t done = 0;
	while (done < data.size()) {
		const ssize_t n = write(fd, data.data() + done, data.size() - done);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			const std::string why = std::strerror(errno);
			close(fd);
			unlink(tmp.c_str());
			return "cannot write " + tmp + ": " + why;
		}
		done += static_cast<size_t>(n);
	}
	const bool synced = fsync(fd) == 0;
	if (close(fd) != 0 || (!synced && !allow_replace_fallback)) {
		const std::string why = std::strerror(errno);
		unlink(tmp.c_str());
		return "cannot write " + tmp + ": " + why;
	}
	if (rename(tmp.c_str(), path.c_str()) != 0) {
		if (!allow_replace_fallback) {
			const std::string why = std::strerror(errno);
			unlink(tmp.c_str());
			return "cannot replace " + path + ": " + why;
		}
		// some file systems refuse to rename over a file: remove it and try once more
		unlink(path.c_str());
		if (rename(tmp.c_str(), path.c_str()) != 0) {
			const std::string why = std::strerror(errno);
			unlink(tmp.c_str());
			return "cannot rename " + tmp + ": " + why;
		}
	}
	(void)chmod(path.c_str(), 0666);
	return std::string();
}

PreferencesParse PreferencesFile::load() const {
	PreferencesParse r;
	if (path_.empty())
		return r;
	std::string text;
	if (!read_whole_file(path_, text, 1 << 16)) {
		r.note = "no preferences file";
		return r;
	}
	return parse_preferences(text);
}

std::string PreferencesFile::save(const Preferences &p) const {
	if (path_.empty())
		return std::string();
	return write_file_atomic(path_, serialise_preferences(p));
}

bool PreferencesKeeper::update(double dt, const Preferences &now) {
	if (!file_.persistent())
		return false;
	if (now != seen_) {
		seen_ = now;
		quiet_ = 0.0;
	} else {
		quiet_ += dt;
	}
	if (now != saved_ && quiet_ >= kSettleSeconds) {
		write(now);
		return true;
	}
	return false;
}

void PreferencesKeeper::flush(const Preferences &now) {
	if (file_.persistent() && now != saved_)
		write(now);
}

void PreferencesKeeper::write(const Preferences &now) {
	error_ = file_.save(now);
	writes_++;
	if (!error_.empty() && !reported_) {
		reported_ = true;
		std::fprintf(stderr, "[Debrid Manager] preferences are not saved (%s); keeping them in memory\n", error_.c_str());
	}
	// A failed write is not retried every frame: the next change tries again
	saved_ = now;
}

} // namespace dm
