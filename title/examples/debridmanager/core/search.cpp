#include "search.hpp"

#include <algorithm>
#include <cctype>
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

bool shown(const Hit &hit, std::string_view query, const lib::QuickSet &quick, std::string_view asked_query, std::string_view asked_platform) {
	if (request_query(query, quick) == asked_query && request_platform(query, quick) == asked_platform)
		return true;
	return hit_matches(hit, query, quick);
}

std::string request_query(std::string_view query, const lib::QuickSet &quick) {
	std::string q = trim(query);
	if (q.empty()) {
		const bool ps4 = quick.has(lib::Quick::Ps4), ps5 = quick.has(lib::Quick::Ps5);
		bool extra = false;
		for (lib::Quick k : {lib::Quick::Fpkg, lib::Quick::Pkg, lib::Quick::Ppsa})
			extra = extra || quick.has(k);
		if (!extra && ps4 && !ps5) return q;       // empty catalogue request uses platform=ps4
		if (!extra && ps5 && !ps4) return q;       // empty catalogue request searches PS5
		if (ps4 && ps5) q = "PS4 PS5";
		else if (ps5) q = "PS5";
		else if (ps4) q = "PS4";
		for (lib::Quick k : {lib::Quick::Fpkg, lib::Quick::Pkg, lib::Quick::Ppsa})
			if (quick.has(k)) {
				if (!q.empty()) q += ' ';
				q += lib::quick_label(k);
			}
		return q;
	}
	const std::string low = lib::lower(q);
	auto has_token = [&](const char *token) {
		const std::string word = lib::lower(token);
		size_t at = low.find(word);
		while (at != std::string::npos) {
			const bool left = at == 0 || !std::isalnum(static_cast<unsigned char>(low[at - 1]));
			const size_t end = at + word.size();
			const bool right = end >= low.size() || !std::isalnum(static_cast<unsigned char>(low[end]));
			if (left && right) return true;
			at = low.find(word, at + 1);
		}
		return false;
	};
	auto add = [&](const char *token) {
		if (has_token(token)) return;
		q += ' ';
		q += token;
	};
	if (quick.has(lib::Quick::Ps4)) add("PS4");
	if (quick.has(lib::Quick::Ps5)) add("PS5");
	for (lib::Quick k : {lib::Quick::Fpkg, lib::Quick::Pkg, lib::Quick::Ppsa})
		if (quick.has(k)) add(lib::quick_label(k));
	return q;
}

std::string request_platform(std::string_view query, const lib::QuickSet &quick) {
	if (!trim(query).empty() || !request_query(query, quick).empty()) return std::string();
	if (quick.has(lib::Quick::Ps4) && !quick.has(lib::Quick::Ps5)) return "ps4";
	return std::string();
}

bool probeable(lib::Provider provider) {
	// Only enable Cached only for providers with a cache probe in the service.
	return provider == lib::Provider::TorBox || provider == lib::Provider::Premiumize;
}

bool opens(const Hit &hit, lib::Provider provider) { return probeable(provider) && hit.checked && hit.cached == Cache::Cached; }

bool installable(const Hit &hit) {
	for (const std::string &f : hit.files)
		if (lib::is_pkg(lib::base_of(f)))
			return true;
	return lib::is_pkg(hit.title);
}

std::string extension(const Hit &hit) {
	if (hit.files.size() != 1)
		return std::string();
	// only what games come in: the one name can also be a folder's (Premiumize gives no other), as in "Some game v1.02"
	const std::string name = lib::lower(lib::base_of(hit.files.front()));
	for (const char *known : {"zip", "rar", "7z", "pkg", "exfat", "ffpkg", "ffpfsc", "ffpfs", "iso"})
		if (name.ends_with(std::string(".") + known)) {
			std::string out = known;
			for (char &c : out)
				c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
			return out;
		}
	return std::string();
}

Shape shape_of(const Hit &hit) {
	if (installable(hit))
		return Shape::Package;
	return extension(hit).empty() ? Shape::Folder : Shape::File;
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
