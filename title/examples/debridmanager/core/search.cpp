#include "search.hpp"

#include <algorithm>
#include <unordered_set>

namespace dm::search {

namespace {

std::string trim(std::string_view s) {
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
		a++;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
		b--;
	return std::string(s.substr(a, b - a));
}

int64_t int_or_unknown(const json::Value &v) {
	if (v.is_number())
		return static_cast<int64_t>(v.as_double());
	if (v.is_string()) {
		const std::string s = v.as_string();
		if (!s.empty())
			return lib::number_of(v);
	}
	return lib::kUnknown;
}

Hit parse_hit(const json::Value &v) {
	Hit h;
	h.hash = lib::lower(v.str("hash"));
	h.title = v.str("title");
	h.source = v.str("source");
	h.origin = v.str("origin");
	h.size = int_or_unknown(v["size_bytes"]);
	h.seeders = int_or_unknown(v["seeders"]);
	h.date = v.str("date");
	h.details = v.str("details");
	h.magnet = v.str("magnet");
	h.age_text = v.str("age_text");
	if (v["cached"].is_bool())
		h.cached = v["cached"].as_bool() ? Cache::Cached : Cache::NotCached;
	h.checked = v["checked"].is_bool() && v["checked"].as_bool();
	for (const json::Value &f : v["files"].items())
		if (f.is_string() && !f.as_string().empty())
			h.files.push_back(f.as_string());
	return h;
}

} // namespace

Reply parse_reply(const json::Value &value) {
	Reply r;
	if (!value.is_object())
		return r;
	r.query = value.str("query");
	r.platform = value.str("platform");
	r.provider = value.str("provider");
	r.cached_from_cache = value["cached_from_cache"].is_bool() && value["cached_from_cache"].as_bool();
	r.generated_at = value.integer("generated_at", 0);
	r.stale = value["stale"].is_bool() && value["stale"].as_bool();
	const json::Value &sources = value["sources"];
	if (sources.is_object()) {
		for (size_t i = 0; i < sources.size(); i++) {
			const json::Value &sv = sources.value_at(i);
			if (sv.is_string())
				r.sources.emplace_back(sources.key_at(i), sv.as_string());
		}
	}
	for (const json::Value &hv : value["hits"].items()) {
		if (!hv.is_object())
			continue;
		Hit h = parse_hit(hv);
		if (h.hash.empty())
			continue;
		r.hits.push_back(std::move(h));
	}
	return r;
}

std::string hit_text(const Hit &hit) {
	std::string text = hit.title;
	for (const std::string &f : hit.files) {
		text += '\n';
		text += f;
	}
	return text;
}

bool hit_matches(const Hit &hit, std::string_view query, const lib::QuickSet &quick) {
	const std::string q = lib::lower(trim(query));
	if (!q.empty()) {
		bool found = lib::lower(hit.title).find(q) != std::string::npos;
		if (!found)
			for (const std::string &f : hit.files)
				if (lib::lower(f).find(q) != std::string::npos) {
					found = true;
					break;
				}
		if (!found)
			return false;
	}
	if (quick.any())
		return lib::quick_matches(hit_text(hit), quick);
	return true;
}

bool probeable(lib::Provider provider) { return provider != lib::Provider::RealDebrid; }

bool installable(const Hit &hit) {
	for (const std::string &f : hit.files)
		if (lib::is_pkg(lib::base_of(f)))
			return true;
	return lib::is_pkg(hit.title);
}

void arrange(std::vector<const Hit *> &hits, bool cached_only) {
	std::erase_if(hits, [cached_only](const Hit *h) { return cached_only && (h->cached != Cache::Cached || !h->checked); });
	auto rank = [](const Hit *h) { return h->cached == Cache::Cached ? 0 : h->cached == Cache::NotCached ? 1 : 2; };
	std::stable_sort(hits.begin(), hits.end(), [rank](const Hit *a, const Hit *b) {
		const int ra = rank(a), rb = rank(b);
		if (ra != rb)
			return ra < rb;
		if (a->seeders != b->seeders) {
			if (a->seeders == lib::kUnknown)
				return false;
			if (b->seeders == lib::kUnknown)
				return true;
			return a->seeders > b->seeders;
		}
		const int c = lib::natural_compare(a->title, b->title);
		if (c != 0)
			return c < 0;
		return a->hash < b->hash;
	});
}

std::vector<std::string> probe_hashes(const std::vector<Hit> &hits) {
	std::vector<std::string> out;
	std::unordered_set<std::string> seen;
	for (const Hit &h : hits) {
		if (h.checked || h.hash.empty())
			continue;
		if (seen.insert(h.hash).second)
			out.push_back(h.hash);
	}
	return out;
}

} // namespace dm::search
