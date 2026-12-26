// Live game search model (core/search.hpp): reply parsing tolerant of unknown and missing fields, the library quick
// filters over hits and their files, cache probing policy, installability, probe lists and the order hits are shown.
#include "check.hpp"
#include "json.hpp"
#include "search.hpp"

#include <string>
#include <vector>

using namespace dm;
using namespace dm::search;

namespace {

json::Value parse(const std::string &text) {
	json::ParseResult r = json::parse(text);
	if (!r.ok)
		std::printf("  parse error: %s\n", r.error.c_str());
	return r.value;
}

Hit hit(const std::string &hash, const std::string &title, Cache cached, bool checked, int64_t seeders,
        std::vector<std::string> files = {}) {
	Hit h;
	h.hash = hash;
	h.title = title;
	h.source = "knaben";
	h.cached = cached;
	h.checked = checked;
	h.seeders = seeders;
	h.files = std::move(files);
	return h;
}

std::vector<std::string> titles(const std::vector<const Hit *> &hits) {
	std::vector<std::string> out;
	for (const Hit *h : hits)
		out.push_back(h->title);
	return out;
}

std::vector<const Hit *> pointers(const std::vector<Hit> &hits) {
	std::vector<const Hit *> out;
	for (const Hit &h : hits)
		out.push_back(&h);
	return out;
}

lib::QuickSet quick(std::initializer_list<lib::Quick> on) {
	lib::QuickSet set;
	for (lib::Quick q : on)
		set.on[static_cast<int>(q)] = true;
	return set;
}

} // namespace

TEST(search_reply_parses_hits_and_sources_and_tolerates_unknown_fields) {
	const json::Value v = parse(R"({
		"query": "elden ring",
		"platform": "ps5",
		"provider": "torbox",
		"cached_from_cache": true,
		"stale": false,
		"generated_at": 1766700000,
		"sources": {"knaben": "ok", "btdig": "timeout"},
		"future_top_level": {"nested": [1, 2, 3]},
		"hits": [
			{
				"hash": "ABCDEF0123456789ABCDEF0123456789ABCDEF01",
				"title": "Elden Ring PS5 PPSA01234.pkg",
				"source": "knaben",
				"origin": "RuTracker.org",
				"size_bytes": "68719476736",
				"seeders": 42,
				"date": "2026-12-20",
				"details": "https://example.test/details",
				"magnet": "magnet:?xt=urn:btih:abcdef",
				"cached": true,
				"checked": true,
				"files": ["Elden Ring PS5 PPSA01234.pkg"],
				"unknown_member": [true, null],
				"swarm": {"peers": 7}
			},
			{
				"hash": "btdig00000000000000000000000000000000000002",
				"title": "Elden Ring PS4 PKG",
				"source": "btdig",
				"age_text": "2 days",
				"seeders": null,
				"unknown_flag": "yes"
			},
			{
				"title": "no hash at all"
			},
			"not an object"
		]
	})");
	const search::Reply r = parse_reply(v);
	CHECK_EQ(r.query, "elden ring");
	CHECK_EQ(r.platform, "ps5");
	CHECK_EQ(r.provider, "torbox");
	CHECK(r.cached_from_cache);
	CHECK(!r.stale);
	CHECK_EQ(r.generated_at, 1766700000);
	CHECK_EQ(r.sources.size(), size_t(2));
	CHECK_EQ(r.source_state("knaben"), "ok");
	CHECK_EQ(r.source_state("btdig"), "timeout");
	CHECK_EQ(r.source_state("missing"), "");
	CHECK_EQ(r.hits.size(), size_t(2));

	const Hit &a = r.hits[0];
	CHECK_EQ(a.hash, "abcdef0123456789abcdef0123456789abcdef01");
	CHECK_EQ(a.title, "Elden Ring PS5 PPSA01234.pkg");
	CHECK_EQ(a.source, "knaben");
	CHECK_EQ(a.origin, "RuTracker.org");
	CHECK_EQ(a.size, int64_t(68719476736LL));
	CHECK_EQ(a.seeders, int64_t(42));
	CHECK_EQ(a.date, "2026-12-20");
	CHECK_EQ(a.details, "https://example.test/details");
	CHECK_EQ(a.magnet, "magnet:?xt=urn:btih:abcdef");
	CHECK(a.cached == Cache::Cached);
	CHECK(a.checked);
	CHECK_EQ(a.files.size(), size_t(1));
	CHECK_EQ(a.files[0], "Elden Ring PS5 PPSA01234.pkg");

	const Hit &b = r.hits[1];
	CHECK_EQ(b.hash, "btdig00000000000000000000000000000000000002");
	CHECK_EQ(b.source, "btdig");
	CHECK_EQ(b.age_text, "2 days");
	CHECK_EQ(b.size, lib::kUnknown);
	CHECK_EQ(b.seeders, lib::kUnknown);
	CHECK(b.cached == Cache::Unknown);
	CHECK(!b.checked);
	CHECK(b.files.empty());
}

TEST(search_reply_tolerates_missing_sources_and_empty_answers) {
	const search::Reply r = parse_reply(parse(R"({"query": "x", "hits": [{"hash": "aa", "title": "Game PS5", "size_bytes": 1024, "seeders": 3, "cached": false, "checked": true}]})"));
	CHECK(r.sources.empty());
	CHECK_EQ(r.source_state("knaben"), "");
	CHECK(!r.cached_from_cache);
	CHECK(!r.stale);
	CHECK_EQ(r.generated_at, 0);
	CHECK_EQ(r.hits.size(), size_t(1));
	CHECK_EQ(r.hits[0].size, int64_t(1024));
	CHECK_EQ(r.hits[0].seeders, int64_t(3));
	CHECK(r.hits[0].cached == Cache::NotCached);
	CHECK(r.hits[0].checked);

	const search::Reply empty = parse_reply(parse(R"({})"));
	CHECK(empty.hits.empty());
	CHECK(empty.sources.empty());
	const search::Reply not_object = parse_reply(parse(R"([1, 2, 3])"));
	CHECK(not_object.hits.empty());
	CHECK(not_object.query.empty());
}

TEST(search_quick_filter_matrix_without_and_with_a_query) {
	const Hit ps4_fpkg = hit("01", "Elden Ring PS4 FPKG", Cache::Cached, true, 10);
	const Hit ps5_pkg = hit("02", "Elden Ring PS5 PPSA01234", Cache::Cached, true, 10, {"Elden.Ring.PPSA01234.pkg"});
	const Hit ps4_pkg = hit("03", "Elden Ring PS4 PKG CUSA12345", Cache::Cached, true, 10);
	const Hit both_fpkg = hit("04", "Elden Ring PS4 PS5 FPKG", Cache::Cached, true, 10);
	const Hit other_game = hit("05", "Spider-Man PS5 FPKG PPSA09999", Cache::Cached, true, 10);
	const Hit file_only = hit("06", "Elden Ring Collection", Cache::Cached, true, 10, {"Elden Ring PS4 FPKG.pkg", "CUSA77777.pkg"});
	const std::vector<Hit> all = {ps4_fpkg, ps5_pkg, ps4_pkg, both_fpkg, other_game, file_only};

	auto matched = [&](const Hit &h, const char *query, const lib::QuickSet &q) { return hit_matches(h, query, q); };

	// no filters, no query: every hit
	for (const Hit &h : all)
		CHECK(matched(h, "", lib::QuickSet{}));

	// PS4 only matches PS4 titles, CUSA IDs and files listing PS4
	CHECK(matched(ps4_fpkg, "", quick({lib::Quick::Ps4})));
	CHECK(!matched(ps5_pkg, "", quick({lib::Quick::Ps4})));
	CHECK(matched(ps4_pkg, "", quick({lib::Quick::Ps4})));
	CHECK(matched(both_fpkg, "", quick({lib::Quick::Ps4})));
	CHECK(!matched(other_game, "", quick({lib::Quick::Ps4})));
	CHECK(matched(file_only, "", quick({lib::Quick::Ps4})));

	// PS5 only matches PS5 words, PPSA IDs and files listing them
	CHECK(!matched(ps4_fpkg, "", quick({lib::Quick::Ps5})));
	CHECK(matched(ps5_pkg, "", quick({lib::Quick::Ps5})));
	CHECK(!matched(ps4_pkg, "", quick({lib::Quick::Ps5})));
	CHECK(matched(both_fpkg, "", quick({lib::Quick::Ps5})));
	CHECK(matched(other_game, "", quick({lib::Quick::Ps5})));

	// PS4 and PS5 together mean either
	const lib::QuickSet either = quick({lib::Quick::Ps4, lib::Quick::Ps5});
	for (const Hit &h : all)
		CHECK(matched(h, "", either));

	// FPKG matches "fpkg" or a .pkg/.ffpkg file (the web rule); PKG needs a .pkg file
	const lib::QuickSet fpkg = quick({lib::Quick::Fpkg});
	CHECK(matched(ps4_fpkg, "", fpkg));
	CHECK(matched(both_fpkg, "", fpkg));
	CHECK(matched(file_only, "", fpkg));
	CHECK(matched(other_game, "", fpkg));
	CHECK(matched(ps5_pkg, "", fpkg));
	const lib::QuickSet pkg = quick({lib::Quick::Pkg});
	CHECK(matched(ps5_pkg, "", pkg));
	CHECK(matched(file_only, "", pkg));
	CHECK(!matched(ps4_fpkg, "", pkg));
	CHECK(!matched(both_fpkg, "", pkg));

	// PPSA requires a five-digit PPSA title ID
	const lib::QuickSet ppsa = quick({lib::Quick::Ppsa});
	CHECK(matched(ps5_pkg, "", ppsa));
	CHECK(matched(other_game, "", ppsa));
	CHECK(!matched(file_only, "", ppsa));
	CHECK(!matched(both_fpkg, "", ppsa));

	// combinations narrow what is left
	CHECK(matched(file_only, "", quick({lib::Quick::Ps4, lib::Quick::Fpkg, lib::Quick::Pkg})));
	CHECK(!matched(both_fpkg, "", quick({lib::Quick::Ps4, lib::Quick::Fpkg, lib::Quick::Pkg})));
	CHECK(matched(other_game, "", quick({lib::Quick::Ps5, lib::Quick::Fpkg, lib::Quick::Ppsa})));
	CHECK(!matched(both_fpkg, "", quick({lib::Quick::Ps5, lib::Quick::Fpkg, lib::Quick::Ppsa})));

	// typed query reads title and file names, then filters
	const lib::QuickSet ps5_fpkg = quick({lib::Quick::Ps5, lib::Quick::Fpkg});
	CHECK(matched(other_game, "spider", ps5_fpkg));
	CHECK(!matched(other_game, "elden", ps5_fpkg));
	CHECK(matched(both_fpkg, "elden", ps5_fpkg));
	CHECK(matched(file_only, "fpkg.pkg", quick({lib::Quick::Ps4})));   // matched through its files
	CHECK(!matched(file_only, "spider", quick({lib::Quick::Ps4})));
	CHECK(!matched(ps4_fpkg, "elden ring", quick({lib::Quick::Ps5})));   // query ok, filter rejects
	CHECK(matched(both_fpkg, "  ELDEN ring ", quick({lib::Quick::Ps4}))); // case-insensitive, trimmed
}

TEST(search_shows_everything_the_indexes_found_for_what_was_asked) {
	const Hit dots = hit("01", "Astro.Bot.PS5-DUPLEX", Cache::Cached, true, 10);
	const Hit dash = hit("02", "Marvels Spider-Man 2 PS5", Cache::Cached, true, 10);
	const lib::QuickSet none, pkg = quick({lib::Quick::Pkg});
	CHECK(shown(dots, "astro bot", none, "astro bot", ""));
	CHECK(shown(dash, "spider man 2", none, "spider man 2", ""));
	// PKG was part of the question: a result without a list of files stays
	CHECK(shown(dots, "astro bot", pkg, request_query("astro bot", pkg), ""));
	// while the player types on, the text narrows what is there
	CHECK(shown(dash, "marvels", none, "", ""));
	CHECK(!shown(dots, "marvels", none, "", ""));
}

TEST(search_request_query_adds_active_quick_filters_as_search_terms) {
	CHECK_EQ(request_query("elden ring", lib::QuickSet{}), std::string("elden ring"));
	CHECK_EQ(request_query("elden ring", quick({lib::Quick::Ps5, lib::Quick::Pkg})), std::string("elden ring PS5 PKG"));
	CHECK_EQ(request_query("elden ps5", quick({lib::Quick::Ps5})), std::string("elden ps5"));
	CHECK_EQ(request_query("", lib::QuickSet{}), std::string(""));
	CHECK_EQ(request_query("", quick({lib::Quick::Ps4})), std::string(""));
	CHECK_EQ(request_query("", quick({lib::Quick::Ps5})), std::string(""));
	CHECK_EQ(request_query("", quick({lib::Quick::Pkg})), std::string("PKG"));
	CHECK_EQ(request_query("", quick({lib::Quick::Ps5, lib::Quick::Pkg})), std::string("PS5 PKG"));
	CHECK_EQ(request_query("", quick({lib::Quick::Ps4, lib::Quick::Ps5})), std::string("PS4 PS5"));
	CHECK_EQ(request_platform("elden ring", lib::QuickSet{}), std::string(""));
	CHECK_EQ(request_platform("elden ring", quick({lib::Quick::Ps4})), std::string(""));
	CHECK_EQ(request_platform("", lib::QuickSet{}), std::string(""));
	CHECK_EQ(request_platform("", quick({lib::Quick::Ps5})), std::string(""));
	CHECK_EQ(request_platform("", quick({lib::Quick::Ps4})), std::string("ps4"));
	CHECK_EQ(request_platform("", quick({lib::Quick::Ps4, lib::Quick::Ps5})), std::string(""));
	CHECK_EQ(request_platform("", quick({lib::Quick::Ps4, lib::Quick::Pkg})), std::string(""));
}

TEST(search_cache_checks_require_an_implemented_probe) {
	CHECK(search::probeable(lib::Provider::TorBox));
	CHECK(search::probeable(lib::Provider::Premiumize));
	CHECK(!search::probeable(lib::Provider::RealDebrid));
	CHECK(!search::probeable(static_cast<lib::Provider>(lib::kProviderCount)));
}

TEST(search_installable_when_a_pkg_file_or_the_title_is_a_package) {
	CHECK(search::installable(hit("a", "Game PS5", Cache::Unknown, false, 1, {"dir/Game PPSA01234.pkg"})));
	CHECK(search::installable(hit("a", "Game.PS5.PKG", Cache::Unknown, false, 1, {"Game.bin"})));
	CHECK(search::installable(hit("a", "Game.pkg", Cache::Unknown, false, 1)));
	CHECK(!search::installable(hit("a", "Game PS5 PKG PPSA01234", Cache::Unknown, false, 1, {"Game.bin", "Game.dat"})));
	CHECK(!search::installable(hit("a", "", Cache::Unknown, false, 1)));
}

TEST(search_probe_hashes_lists_each_unchecked_hash_once) {
	const std::vector<Hit> hits = {
		hit("aa", "Checked cached", Cache::Cached, true, 5),
		hit("bb", "Unchecked one", Cache::Unknown, false, 5),
		hit("bb", "Unchecked duplicate", Cache::Unknown, false, 4),
		hit("cc", "Checked uncached", Cache::NotCached, true, 3),
		hit("dd", "Unchecked two", Cache::NotCached, false, 2),
		hit("", "No hash", Cache::Unknown, false, 1),
	};
	const std::vector<std::string> probes = search::probe_hashes(hits);
	CHECK_EQ(probes.size(), size_t(2));
	CHECK_EQ(probes[0], "bb");
	CHECK_EQ(probes[1], "dd");
}

TEST(search_cached_only_hides_unchecked_and_uncached_hits) {
	const std::vector<Hit> hits = {
		hit("01", "Cached low", Cache::Cached, true, 2),
		hit("02", "Not cached", Cache::NotCached, true, 90),
		hit("03", "Unknown unchecked", Cache::Unknown, false, 80),
		hit("04", "Cached claiming unchecked", Cache::Cached, false, 70),
		hit("05", "Cached high", Cache::Cached, true, 50),
	};
	std::vector<const Hit *> shown = pointers(hits);
	arrange(shown, true);
	CHECK_EQ(titles(shown).size(), size_t(2));
	CHECK_EQ(titles(shown)[0], "Cached high");
	CHECK_EQ(titles(shown)[1], "Cached low");
}

TEST(search_order_cached_first_then_uncached_then_seeders_then_title) {
	const std::vector<Hit> hits = {
		hit("ff", "Cached unknown seeders", Cache::Cached, true, lib::kUnknown),
		hit("02", "Not cached 40", Cache::NotCached, true, 40),
		hit("03", "Unknown 100", Cache::Unknown, false, 100),
		hit("04", "Cached game 2", Cache::Cached, true, 10),
		hit("00", "Cached game 10", Cache::Cached, true, 10),
		hit("05", "Cached game 10", Cache::Cached, true, 10),   // same title, hash breaks the tie
		hit("06", "Cached alpha", Cache::Cached, true, 10),
		hit("07", "Not cached unknown", Cache::NotCached, true, lib::kUnknown),
		hit("08", "Not cached 50", Cache::NotCached, true, 50),
	};
	std::vector<const Hit *> shown = pointers(hits);
	arrange(shown, false);
	const std::vector<std::string> order = titles(shown);
	CHECK_EQ(order.size(), hits.size());
	CHECK_EQ(order[0], "Cached alpha");
	CHECK_EQ(order[1], "Cached game 2");
	CHECK_EQ(order[2], "Cached game 10");
	CHECK_EQ(order[3], "Cached game 10");
	CHECK_EQ(order[4], "Cached unknown seeders");
	CHECK_EQ(order[5], "Not cached 50");
	CHECK_EQ(order[6], "Not cached 40");
	CHECK_EQ(order[7], "Not cached unknown");
	CHECK_EQ(order[8], "Unknown 100");
	// ties with the same title are broken by hash
	CHECK_EQ(shown[2]->hash, "00");
	CHECK_EQ(shown[3]->hash, "05");
}

TEST(only_what_a_service_already_has_opens) {
	const Hit cached = hit("00", "Cached", Cache::Cached, true, 1);
	const Hit missing = hit("01", "Not cached", Cache::NotCached, true, 1);
	const Hit unknown = hit("02", "Not checked", Cache::Unknown, false, 1);
	const Hit old = hit("03", "Checked long ago", Cache::Cached, false, 1);
	for (lib::Provider p : {lib::Provider::TorBox, lib::Provider::Premiumize}) {
		CHECK(opens(cached, p));
		CHECK(!opens(missing, p) && !opens(unknown, p) && !opens(old, p));
	}
	CHECK(!opens(cached, lib::Provider::RealDebrid) && !opens(cached, lib::Provider::AllDebrid));
}

TEST(one_file_is_not_shown_as_a_folder) {
	auto shape = [](std::vector<std::string> files, const char *title = "Some game") { return shape_of(hit("00", title, Cache::Cached, true, 1, std::move(files))); };
	CHECK(shape({"PPSA21564/PPSA21564.7z"}) == Shape::File);
	CHECK(shape({"Game/Game.zip"}) == Shape::File && shape({"Game.RAR"}) == Shape::File);
	CHECK(shape({"Game/Game.exfat"}) == Shape::File && shape({"Game/Game.ffpfsc"}) == Shape::File && shape({"Game.ffpkg"}) == Shape::File);
	CHECK(shape({"Game/Game.pkg"}) == Shape::Package);
	CHECK(shape({"Game/a.pkg", "Game/readme.txt"}) == Shape::Package);
	CHECK(shape({"Game/a.7z", "Game/b.7z"}) == Shape::Folder);
	// Premiumize names the whole thing only, and that can be a folder; without names there is no telling
	CHECK(shape({"Some game v1.02"}) == Shape::Folder);
	CHECK(shape({}) == Shape::Folder);
	CHECK_EQ(extension(hit("00", "x", Cache::Cached, true, 1, {"PPSA21564 v1.007/PPSA21564.7z"})), "7Z");
	CHECK(extension(hit("00", "x", Cache::Cached, true, 1, {"a.7z", "b.7z"})).empty());
	CHECK(extension(hit("00", "x", Cache::Cached, true, 1, {"Some game v1.02"})).empty());
}

TEST_MAIN()
