// The provider library model: normalization per provider, sorting with unknowns last, search that keeps an
// entry whose file matched, paging, Premiumize download groups, the downloads a button turns into.
#include "check.hpp"
#include "library.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace dm;
using namespace dm::lib;

namespace {

constexpr int64_t GB = 1024LL * 1024 * 1024, MB = 1024LL * 1024;

std::string fixture(const std::string &name) {
	const char *dir = std::getenv("DM_FIXTURES");
	std::ifstream file(std::string(dir ? dir : ".") + "/" + name, std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

json::Value parse(const std::string &text) {
	json::ParseResult r = json::parse(text);
	if (!r.ok)
		std::printf("  parse error: %s\n", r.error.c_str());
	return r.value;
}

json::Value load(const std::string &name) { return parse(fixture(name)); }

Reply ok(const std::string &text) {
	Reply r;
	r.ok = true;
	r.status = 200;
	r.json = parse(text);
	return r;
}

Reply failed(const std::string &error) {
	Reply r;
	r.error = error;
	r.status = 502;
	return r;
}

const Entry *by_id(const std::vector<Entry> &v, const std::string &id) {
	for (const Entry &e : v)
		if (e.id == id)
			return &e;
	return nullptr;
}

} // namespace

// ---------- helpers ----------

TEST(path_helpers_follow_the_web_page) {
	CHECK_EQ(dir_of("a/b/c.txt"), std::string("a/b"));
	CHECK_EQ(dir_of("/a/c.txt"), std::string("a"));
	CHECK_EQ(dir_of("c.txt"), std::string(""));
	CHECK_EQ(dir_of("/c.txt"), std::string(""));
	CHECK_EQ(base_of("a/b/c.txt"), std::string("c.txt"));
	CHECK_EQ(base_of("c.txt"), std::string("c.txt"));
	CHECK(is_pkg("Game.PKG") && is_pkg("x.pkg") && !is_pkg("x.pkg.txt") && !is_pkg("pkg"));
	CHECK(is_archive("a.zip") && is_archive("a.RAR") && is_archive("a.r01") && is_archive("a.s12") && !is_archive("a.pkg") && !is_archive("a.rxx"));
}

TEST(natural_compare_counts_digit_runs_by_value_and_ignores_case) {
	CHECK(natural_compare("file2", "file10") < 0);
	CHECK(natural_compare("File10", "file2") > 0);
	CHECK_EQ(natural_compare("ABC", "abc"), 0);
	CHECK(natural_compare("a", "b") < 0);
	CHECK(natural_compare("a", "ab") < 0);
	CHECK(natural_compare("a007", "a7") == 0);
	CHECK(natural_compare("x1y", "x1z") < 0);
	CHECK(natural_compare("", "a") < 0);
}

TEST(numbers_and_dates_unknown_stays_unknown) {
	CHECK_EQ(number_of(parse("12")), int64_t(12));
	CHECK_EQ(number_of(parse("\"34\"")), int64_t(34));
	CHECK_EQ(number_of(parse("0")), int64_t(0)); // a real zero is a size
	CHECK_EQ(number_of(parse("null")), kUnknown);
	CHECK_EQ(number_of(parse("\"\"")), kUnknown);
	CHECK_EQ(number_of(parse("-5")), kUnknown);
	CHECK_EQ(number_of(parse("\"abc\"")), kUnknown);
	CHECK_EQ(number_of(parse("true")), kUnknown);

	CHECK_EQ(instant_of(parse("\"2024-05-01T10:00:00Z\"")), int64_t(1714557600000));
	CHECK_EQ(instant_of(parse("\"2024-05-01T10:00:00.250Z\"")), int64_t(1714557600250));
	CHECK_EQ(instant_of(parse("\"2024-05-01T12:00:00+02:00\"")), int64_t(1714557600000)); // offsets count
	CHECK_EQ(instant_of(parse("\"2024-05-01T10:00:00-0130\"")), int64_t(1714557600000 + 5400000));
	CHECK_EQ(instant_of(parse("\"2024-05-01\"")), int64_t(1714521600000));
	CHECK_EQ(instant_of(parse("1714557600")), int64_t(1714557600000)); // numbers are seconds
	CHECK_EQ(instant_of(parse("\"1714557600\"")), int64_t(1714557600000));
	CHECK_EQ(instant_of(parse("null")), kUnknown);
	CHECK_EQ(instant_of(parse("0")), kUnknown); // never 1 January 1970
	CHECK_EQ(instant_of(parse("\"\"")), kUnknown);
	CHECK_EQ(instant_of(parse("\"yesterday\"")), kUnknown);
	CHECK_EQ(instant_of(parse("\"2024-13-01\"")), kUnknown);

	CHECK_EQ(format_date(1714557600000, false), std::string("01/05/24"));
	CHECK_EQ(format_date(1714557600000, true), std::string("05/01/24"));
	CHECK_EQ(format_date(kUnknown, false), std::string(""));
}

// ---------- normalization ----------

TEST(torbox_rows_become_entries) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	CHECK_EQ(v.size(), size_t(10));
	const Entry &e = v[0];
	CHECK(e.provider == Provider::TorBox && e.source == Source::Torrents);
	CHECK_EQ(e.key, std::string("torbox:torrents:1001"));
	CHECK_EQ(e.id, std::string("1001"));
	CHECK_EQ(e.size, 22 * GB + 400 * MB);
	CHECK_EQ(e.added, int64_t(1795892651000));
	CHECK(e.ready && e.state == State::Ready);
	CHECK_EQ(e.state_text, std::string("ready")); // "cached" is not worth saying
	CHECK(e.has_files);
	CHECK_EQ(e.files.size(), size_t(3));
	CHECK_EQ(e.files[0].id, std::string("1"));
	CHECK_EQ(e.files[0].job_name, std::string("UP0001-CUSA00001_00-STARFALLRACERS0-A0107-V0100.pkg")); // short_name
	CHECK_EQ(e.files[0].size, 21 * GB);
	CHECK(capabilities(e).multiple && capabilities(e).zip && !capabilities(e).single_pkg);
	// a single .pkg is a Install-able single
	const Entry *demo = by_id(v, "1002");
	CHECK(demo && capabilities(*demo).single_pkg && !capabilities(*demo).multiple);
	// unknown size and date stay unknown
	const Entry *mystery = by_id(v, "1005");
	CHECK(mystery && mystery->size == kUnknown && mystery->added == kUnknown);
	CHECK(mystery->files[0].size == kUnknown);
	// not ready: busy with a percentage, and not in the library
	const Entry *busy = by_id(v, "1004");
	CHECK(busy && !busy->ready && busy->state == State::Busy);
	CHECK_EQ(busy->state_text, std::string("downloading 43%"));
	CHECK(!library_ready(*busy));
	CHECK(library_ready(e));
}

TEST(torbox_states_follow_the_web_page) {
	json::Value row = parse("{\"id\":7,\"name\":\"x\",\"download_state\":\"stalled (no seeds)\",\"files\":[]}");
	Entry bad = parse_rows(Source::WebDownloads, parse("{\"data\":[{\"id\":7,\"name\":\"x\",\"download_state\":\"stalled (no seeds)\"}]}"))[0];
	CHECK(bad.state == State::Failed && bad.state_text == "stalled (no seeds)");
	Entry fresh = parse_rows(Source::Usenet, parse("{\"data\":[{\"id\":8}]}"))[0];
	CHECK(fresh.state == State::Busy && fresh.state_text == "processing");
	CHECK_EQ(fresh.name, std::string("(no name)"));
	CHECK_EQ(fresh.key, std::string("torbox:usenet:8"));
	Entry done = parse_rows(Source::Torrents, parse("{\"data\":[{\"id\":9,\"name\":\"y\",\"download_finished\":true,\"download_state\":\"Uploading to your cloud\"}]}"))[0];
	CHECK(done.ready && done.state_text == "ready"); // "Uploading..." is plain too
	// the data may be one object instead of a list
	CHECK_EQ(parse_rows(Source::Torrents, parse("{\"data\":{\"id\":1,\"name\":\"one\"}}")).size(), size_t(1));
	CHECK_EQ(parse_rows(Source::Torrents, parse("{\"data\":null}")).size(), size_t(0));
	// the same id in two sources never collides
	CHECK(parse_rows(Source::Torrents, parse("{\"data\":[{\"id\":5}]}"))[0].key != parse_rows(Source::Usenet, parse("{\"data\":[{\"id\":5}]}"))[0].key);
	(void)row;
}

TEST(real_debrid_rows_become_entries) {
	json::Value reply = load("rd-torrents.json");
	std::vector<Entry> v = parse_rows(Source::RdTorrents, reply);
	CHECK_EQ(v.size(), size_t(3));
	CHECK_EQ(reply_total(reply), int64_t(3));
	CHECK_EQ(v[0].key, std::string("realdebrid:rd-torrents:RDT1ABC"));
	CHECK_EQ(v[0].size, 12 * GB);
	CHECK_EQ(v[0].added, int64_t(1796228410000));
	CHECK(v[0].ready && v[0].links.size() == 2);
	CHECK(capabilities(v[0]).multiple); // two links: View files
	CHECK(!capabilities(v[1]).multiple && capabilities(v[1]).single_pkg); // one link and a .pkg name: Install
	CHECK(v[2].state == State::Busy && v[2].state_text == "downloading 37%" && !library_ready(v[2]));

	std::vector<Entry> h = parse_rows(Source::RdHistory, load("rd-downloads.json"));
	CHECK_EQ(h.size(), size_t(1));
	CHECK_EQ(h[0].size, 900 * MB); // filesize, not bytes
	CHECK_EQ(h[0].host, std::string("1fichier.com"));
	CHECK(library_ready(h[0]) && capabilities(h[0]).single_pkg);
	// history without a link is not ready
	Entry nolink = parse_rows(Source::RdHistory, parse("{\"data\":[{\"id\":\"z\",\"filename\":\"a\"}]}"))[0];
	CHECK(!library_ready(nolink));
}

TEST(premiumize_rows_become_download_groups) {
	std::vector<Entry> c = parse_rows(Source::PmCloud, load("pm-root.json"));
	CHECK_EQ(c.size(), size_t(5)); // 3 folders then 2 files
	CHECK(c[0].group && c[0].size == kUnknown && c[0].target == "fAurora"); // a group has no size until its files are read
	CHECK_EQ(c[0].added, int64_t(1764720000000)); // numeric seconds
	CHECK(capabilities(c[0]).multiple);
	CHECK(!c[3].group && c[3].size == 120 * MB && capabilities(c[3]).single_pkg);
	CHECK(c[4].added == kUnknown && c[4].size == 3 * MB);

	std::vector<Entry> t = parse_rows(Source::PmTransfers, load("pm-transfers.json"));
	CHECK_EQ(t.size(), size_t(3));
	CHECK(t[0].ready && t[0].group && t[0].target == "fAurora" && t[0].size == kUnknown); // size is never given for a transfer
	CHECK(t[1].ready && t[1].target == "fNeon");
	CHECK(!t[2].ready && t[2].state == State::Busy && t[2].state_text == "Processing 31%");
	CHECK(library_ready(t[0]) && !library_ready(t[2]));
}

TEST(a_finished_premiumize_transfer_in_the_cloud_is_shown_once) {
	std::vector<Entry> cloud = parse_rows(Source::PmCloud, load("pm-root.json"));
	std::vector<Entry> transfers = parse_rows(Source::PmTransfers, load("pm-transfers.json"));
	struct Groups : GroupLookup {
		GroupInfo aurora;
		const GroupInfo *group(const std::string &id) const override { return id == "fAurora" ? &aurora : nullptr; }
	} groups;
	std::vector<const Entry *> merged = merge_premiumize(cloud, transfers, groups);
	// 5 cloud entries + tr2 (not in the cloud) + tr3 (running); tr1 is the cloud's Aurora folder
	CHECK_EQ(merged.size(), size_t(7));
	for (const Entry *e : merged)
		CHECK(e->id != "tr1");
	// the transfer is also dropped when its folder is only known as a container of a listed group
	std::vector<Entry> extra = parse_rows(Source::PmTransfers, parse("{\"transfers\":[{\"id\":\"trX\",\"name\":\"sub\",\"status\":\"finished\",\"folder_id\":\"fAuroraDLC\"}]}"));
	groups.aurora.container_ids = {"fAurora", "fAuroraDLC"};
	CHECK_EQ(merge_premiumize(cloud, extra, groups).size(), size_t(5));
	// ... and when it points at a file inside a listed group
	groups.aurora.container_ids = {"fAurora"};
	FileEntry f;
	f.id = "pm1";
	groups.aurora.files.push_back(f);
	std::vector<Entry> byfile = parse_rows(Source::PmTransfers, parse("{\"transfers\":[{\"id\":\"trY\",\"name\":\"one\",\"status\":\"seeding\",\"file_id\":\"pm1\"}]}"));
	CHECK_EQ(merge_premiumize(cloud, byfile, groups).size(), size_t(5));
	// an unfinished one stays even when it points at something listed
	std::vector<Entry> running = parse_rows(Source::PmTransfers, parse("{\"transfers\":[{\"id\":\"trZ\",\"name\":\"r\",\"status\":\"running\",\"folder_id\":\"fAurora\"}]}"));
	CHECK_EQ(merge_premiumize(cloud, running, groups).size(), size_t(6));
}

// ---------- sorting ----------

namespace {
std::vector<Entry> sample() {
	auto make = [](const char *id, const char *name, int64_t size, int64_t added) {
		Entry e;
		e.provider = Provider::TorBox;
		e.source = Source::Torrents;
		e.id = id;
		e.name = name;
		e.size = size;
		e.added = added;
		e.key = std::string("torbox:torrents:") + id;
		return e;
	};
	return {make("1", "beta 10", 5 * GB, 1000), make("2", "Alpha", kUnknown, 3000), make("3", "beta 2", 1 * GB, kUnknown),
	        make("4", "Gamma", 9 * GB, 2000), make("5", "alpha", kUnknown, kUnknown)};
}
std::string order(const std::vector<Entry> &v, Sort s) {
	std::vector<const Entry *> p;
	for (const Entry &e : v)
		p.push_back(&e);
	sort_entries(p, s);
	std::string out;
	for (const Entry *e : p)
		out += e->id;
	return out;
}
} // namespace

TEST(every_sort_puts_unknowns_last_in_both_directions) {
	std::vector<Entry> v = sample();
	// names: natural, case-insensitive; ties (Alpha / alpha) fall to the key
	CHECK_EQ(order(v, Sort::NameAsc), std::string("25314")); // Alpha, alpha, beta 2, beta 10, Gamma
	CHECK_EQ(order(v, Sort::NameDesc), std::string("41325")); // reversed; the tie still goes by key
	// sizes: 4 (9 GB), 1 (5 GB), 3 (1 GB), then the unknowns 2 and 5 by key
	CHECK_EQ(order(v, Sort::SizeDesc), std::string("41325"));
	CHECK_EQ(order(v, Sort::SizeAsc), std::string("31425")); // unknown still last
	// dates: 2 (3000), 4 (2000), 1 (1000), then 3 and 5
	CHECK_EQ(order(v, Sort::DateDesc), std::string("24135"));
	CHECK_EQ(order(v, Sort::DateAsc), std::string("14235"));
	CHECK(std::string(sort_label(Sort::SizeDesc)) == "Largest first" && std::string(sort_label(Sort::DateAsc)) == "Oldest first");
}

TEST(sorting_the_fixture_library_is_stable_and_total) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	std::vector<const Entry *> p;
	for (const Entry &e : v)
		p.push_back(&e);
	for (int s = 0; s < kSortCount; s++) {
		sort_entries(p, static_cast<Sort>(s));
		CHECK_EQ(p.size(), v.size());
		const Entry &last = *p.back();
		if (s == int(Sort::SizeAsc) || s == int(Sort::SizeDesc) || s == int(Sort::DateAsc) || s == int(Sort::DateDesc))
			CHECK_EQ(last.id, std::string("1005")); // the one with no size and no date is last, whichever way
	}
}

// ---------- search ----------

TEST(search_is_case_insensitive_and_keeps_an_entry_whose_file_matched) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	const Entry &starfall = *by_id(v, "1001");
	CHECK(matches(starfall, ""));
	CHECK(matches(starfall, "starfall"));
	CHECK(matches(starfall, "STARFALL"));
	CHECK(matches(starfall, "  starfall  ")); // trimmed
	CHECK(!matches(starfall, "nothing like it"));
	// a file name matches: the entry is kept (the name itself does not contain it)
	CHECK(starfall.name.find("patch") == std::string::npos && starfall.name.find("PATCH") == std::string::npos);
	CHECK(matches(starfall, "patch.pkg"));
	CHECK(matches(starfall, "README.NFO"));
	CHECK(matches(starfall, "update/")); // a path, with its folder
	const Entry &demo = *by_id(v, "1002");
	CHECK(!matches(demo, "patch.pkg"));
	// only a query of spaces matches everything
	CHECK(matches(demo, "   "));
}

// ---------- quick filters ----------

namespace {
struct QuickCase {
	const char *text;
	bool ps4, ps5, fpkg, pkg, ppsa;  // which patterns of the 1.x web UI's quick filters the text satisfies, worked out by hand
};
const QuickCase kQuickCases[] = {
    {"Game.PS4.FPKG-GRP", true, false, true, false, false},
    {"Blue.Demo.PS5.PKG", false, true, true, true, false},
    {"Title CUSA12345 update", true, false, false, false, false},
    {"PPSA01234-app", false, true, false, false, true},
    {"Thing.PPSA123456.x", false, true, false, false, false},  // six digits: PS5 (no lookahead there) but not PPSA ((?!\d))
    {"Game.PS4.PS5.Bundle\nsetup/launch.pkg", true, true, true, true, false},
    {"SuperPS4Game", false, false, false, false, false},  // PS4 inside a word is not a platform
    {"Plain.Archive.zip", false, false, false, false, false},
    {"x.pkgs", false, false, false, false, false},  // .pkg must end the extension
    {"Game.ffpkg", false, false, true, false, false},
    {"cusa1234 short id", false, false, false, false, false},
    {"a_ps5_b", false, true, false, false, false},  // _ is not alphanumeric
};
}  // namespace

TEST(each_quick_pattern_is_the_web_regex) {
	for (const QuickCase &c : kQuickCases) {
		CHECK_EQ(quick_pattern(Quick::Ps4, c.text), c.ps4);
		CHECK_EQ(quick_pattern(Quick::Ps5, c.text), c.ps5);
		CHECK_EQ(quick_pattern(Quick::Fpkg, c.text), c.fpkg);
		CHECK_EQ(quick_pattern(Quick::Pkg, c.text), c.pkg);
		CHECK_EQ(quick_pattern(Quick::Ppsa, c.text), c.ppsa);
	}
	CHECK(quick_pattern(Quick::Ps4, "GAME.PS4"));  // case-insensitive
	CHECK(quick_pattern(Quick::Pkg, "a.PKG"));
}

TEST(quick_filters_combine_by_the_web_rule_in_every_combination) {
	// all 32 subsets: PS4 and PS5 together mean either, FPKG, PKG and PPSA each narrow what is left
	for (unsigned mask = 0; mask < 32; mask++) {
		QuickSet on;
		for (int i = 0; i < kQuickCount; i++)
			on.on[i] = (mask >> i) & 1u;
		CHECK_EQ(on.mask(), mask);
		for (const QuickCase &c : kQuickCases) {
			const bool platforms = !(on.has(Quick::Ps4) || on.has(Quick::Ps5)) || (on.has(Quick::Ps4) && c.ps4) || (on.has(Quick::Ps5) && c.ps5);
			const bool expected = platforms && (!on.has(Quick::Fpkg) || c.fpkg) && (!on.has(Quick::Pkg) || c.pkg) && (!on.has(Quick::Ppsa) || c.ppsa);
			if (quick_matches(c.text, on) != expected)
				std::printf("  mask %u text %s expected %d\n", mask, c.text, expected);
			CHECK_EQ(quick_matches(c.text, on), expected);
		}
	}
	// the ones that tell the rule apart, spelled out
	QuickSet both;
	both.toggle(Quick::Ps4);
	both.toggle(Quick::Ps5);
	CHECK(quick_matches("Game.PS4.FPKG-GRP", both));   // either one
	CHECK(quick_matches("Blue.Demo.PS5.PKG", both));
	CHECK(!quick_matches("Plain.Archive.zip", both));
	QuickSet ps5_pkg;
	ps5_pkg.toggle(Quick::Ps5);
	ps5_pkg.toggle(Quick::Pkg);
	CHECK(quick_matches("Blue.Demo.PS5.PKG", ps5_pkg));
	CHECK(!quick_matches("PPSA01234-app", ps5_pkg));  // PS5 but not a .pkg
	CHECK(!quick_matches("Game.PS4.FPKG-GRP", ps5_pkg));
	QuickSet none;
	CHECK(quick_matches("anything", none));
}

TEST(quick_filters_read_the_files_and_combine_with_the_search) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	const Entry &starfall = *by_id(v, "1001");  // a PS4 release with patch.pkg inside
	QuickSet pkg;
	pkg.toggle(Quick::Pkg);
	CHECK(lower(quick_text(starfall)).find("patch.pkg") != std::string::npos);
	CHECK(matches(starfall, "", pkg));  // .pkg only in a file name
	CHECK(matches(starfall, "starfall", pkg));
	CHECK(!matches(starfall, "nothing like it", pkg));  // the search still applies
	QuickSet ps5;
	ps5.toggle(Quick::Ps5);
	CHECK(!matches(starfall, "starfall", ps5));  // and so do the filters
	CHECK(matches(starfall, "starfall", QuickSet{}));
}

// ---------- paging ----------

namespace {
std::string torbox_page(int from, int count) {
	std::string s = "{\"success\":true,\"data\":[";
	for (int i = 0; i < count; i++) {
		if (i)
			s += ",";
		s += "{\"id\":" + std::to_string(from + i) + ",\"name\":\"n" + std::to_string(from + i) + "\",\"size\":1,\"download_present\":true,\"files\":[{\"id\":1,\"name\":\"f\",\"size\":1}]}";
	}
	return s + "]}";
}
} // namespace

TEST(torbox_pages_by_offset_and_stops_on_a_short_page) {
	SourceList l(Source::Torrents);
	CHECK(l.wants(false, false) && !l.complete);
	std::optional<Request> r = l.begin(false, false);
	CHECK(r.has_value());
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=250&offset=0"));
	CHECK(l.loading && !l.wants(false, false)); // already loading
	CHECK(l.finish(l.version, ok(torbox_page(1, 250))));
	CHECK(l.loaded && !l.complete && !l.loading);
	CHECK_EQ(l.items.size(), size_t(250));
	CHECK(!l.wants(false, false)); // loaded: only fresh or more load again
	r = l.begin(false, true);
	CHECK(r.has_value());
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=250&offset=250")); // offset = what is loaded
	CHECK(l.finish(l.version, ok(torbox_page(251, 40))));
	CHECK(l.complete);
	CHECK_EQ(l.items.size(), size_t(290));
	CHECK(!l.wants(false, true)); // nothing more
	// fresh starts again from the first page and replaces
	r = l.begin(true, false);
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=250&offset=0&fresh=1"));
	CHECK(l.finish(l.version, ok(torbox_page(1, 3))));
	CHECK_EQ(l.items.size(), size_t(3));
	CHECK(l.complete);
}

// ---------- keeping a loaded list current ----------

namespace {
Reply too_large_reply();

// The rows of these ids, in this order, each created `id` hours after the start of June: a list newest first when the ids go down. `sizes` says the size of an id (1 for the others).
std::string page_of(const std::vector<int> &ids, const std::vector<std::pair<int, int>> &sizes = {}) {
	std::string s = "{\"success\":true,\"data\":[";
	for (size_t i = 0; i < ids.size(); i++) {
		int size = 1;
		for (const auto &p : sizes)
			if (p.first == ids[i])
				size = p.second;
		char date[40];
		std::snprintf(date, sizeof date, "2026-06-%02dT%02d:00:00Z", 1 + ids[i] / 24, ids[i] % 24);
		if (i)
			s += ",";
		s += "{\"id\":" + std::to_string(ids[i]) + ",\"name\":\"n" + std::to_string(ids[i]) + "\",\"size\":" + std::to_string(size) +
		     ",\"created_at\":\"" + date + "\",\"download_present\":true,\"files\":[{\"id\":1,\"name\":\"f\",\"size\":1}]}";
	}
	return s + "]}";
}
std::vector<int> range(int from, int to) {   // from, from - 1, ... to (up or down)
	std::vector<int> out;
	for (int i = from; from >= to ? i >= to : i <= to; i += from >= to ? -1 : 1)
		out.push_back(i);
	return out;
}
SourceList loaded(Source source, const std::string &page) {
	SourceList l(source);
	l.begin(false, false);
	l.finish(l.version, ok(page));
	return l;
}
} // namespace

TEST(a_list_is_newest_first_when_its_dates_say_so_and_the_source_can_be) {
	CHECK(newest_first(Source::Torrents) && newest_first(Source::WebDownloads) && newest_first(Source::Usenet));
	CHECK(newest_first(Source::RdTorrents) && newest_first(Source::RdHistory));
	CHECK(!newest_first(Source::PmCloud) && !newest_first(Source::PmTransfers));
	CHECK(loaded(Source::Torrents, page_of(range(50, 11))).ordered_newest_first());
	CHECK(!loaded(Source::Torrents, page_of(range(11, 50))).ordered_newest_first());   // oldest first: a first page says nothing about what is new
	// one pair in fifty may be out of place (a row that moved), a list where more are is not trusted
	std::vector<int> mostly = range(100, 1);
	std::swap(mostly[20], mostly[21]);   // 99 pairs, one of them reversed
	CHECK(loaded(Source::Torrents, page_of(mostly)).ordered_newest_first());
	std::swap(mostly[30], mostly[31]);
	std::swap(mostly[10], mostly[11]);   // three pairs out of 99: more than one in fifty
	CHECK(!loaded(Source::Torrents, page_of(mostly)).ordered_newest_first());
	// a handful of dates prove nothing: until there are kOrderSample pairs of dated neighbours the source's own order is trusted
	CHECK(loaded(Source::Torrents, page_of(range(11, 15))).ordered_newest_first());    // 4 pairs, all reversed
	CHECK(loaded(Source::Torrents, page_of(range(11, 20))).ordered_newest_first());    // 9 pairs
	CHECK(!loaded(Source::Torrents, page_of(range(11, 21))).ordered_newest_first());   // 10 pairs: enough to judge
	CHECK(loaded(Source::Torrents, page_of(range(21, 11))).ordered_newest_first());
	// no dates to look at: the source's own order is trusted
	CHECK(loaded(Source::Torrents, torbox_page(1, 10)).ordered_newest_first());
	CHECK(!loaded(Source::PmCloud, "{\"ok\":true,\"folders\":[],\"files\":[]}").ordered_newest_first());
}

TEST(a_light_page_puts_new_entries_first_updates_changed_ones_and_keeps_the_rest) {
	SourceList l = loaded(Source::Torrents, page_of(range(30, 21)));
	CHECK(!l.light_begin(true).has_value());   // the page after the first needs a first
	std::optional<Request> r = l.light_begin(false);
	CHECK(r.has_value());
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=250&offset=0&fresh=1"));   // the service's cache is bypassed
	CHECK(!l.loading && l.error.empty());                                              // a light refresh is invisible
	// two new (33 and 32, as the provider lists them), 31 never was, 30 .. 21 held, 25 changed its size
	std::vector<int> ids = {33, 32};
	for (int id : range(30, 21))
		ids.push_back(id);
	Refreshed done;
	CHECK(l.light_finish(ok(page_of(ids, {{25, 9}})), false, done) == LightStep::Merged);
	CHECK_EQ(done.added, size_t(2));
	CHECK_EQ(done.changed, size_t(1));
	CHECK_EQ(done.news, size_t(2));
	CHECK(!done.all_new && !done.full_page);
	CHECK_EQ(done.changed_ids.size(), size_t(1));
	CHECK_EQ(l.items.size(), size_t(12));
	CHECK_EQ(l.items[0].id, std::string("33"));
	CHECK_EQ(l.items[1].id, std::string("32"));
	CHECK_EQ(l.items[2].id, std::string("30"));
	for (const Entry &e : l.items)
		if (e.id == "25")
			CHECK_EQ(e.size, int64_t(9));
	// the places are right: another merge finds the same entries where they are, and a new one is still first
	Refreshed again;
	CHECK(l.light_finish(ok(page_of({34})), false, again) == LightStep::Merged);
	CHECK(again.added == 1 && again.changed == 0 && again.all_new);
	CHECK_EQ(l.items[0].id, std::string("34"));
	CHECK_EQ(l.items.size(), size_t(13));
	Refreshed same;
	CHECK(l.light_finish(ok(page_of({34, 33, 32})), false, same) == LightStep::Merged);
	CHECK(!same.different());
	// a page that failed changes nothing; one that was too large comes again smaller
	Refreshed none;
	CHECK(l.light_finish(failed("down"), false, none) == LightStep::Failed);
	CHECK_EQ(l.items.size(), size_t(13));
	CHECK(l.light_finish(too_large_reply(), false, none) == LightStep::Again);
	CHECK_EQ(l.light_retry(false)->path, std::string("list?kind=torrents&limit=125&offset=0&fresh=1"));
	// the page after the first starts where the first one ended
	Refreshed full;
	CHECK(l.light_finish(ok(page_of(range(300, 176))), false, full) == LightStep::Merged);   // 125 rows, all new, as many as asked
	CHECK(full.all_new && full.full_page);
	CHECK_EQ(l.light_begin(true)->path, std::string("list?kind=torrents&limit=125&offset=125&fresh=1"));
	// a source that is read whole has no light refresh
	SourceList pm = loaded(Source::PmCloud, "{\"ok\":true,\"folders\":[],\"files\":[]}");
	CHECK(!pm.light_begin(false).has_value());
	// Real-Debrid asks by page number, at the size its list settled on
	SourceList rd = loaded(Source::RdTorrents, "{\"ok\":true,\"total\":0,\"data\":[]}");
	CHECK_EQ(rd.light_begin(false)->path, std::string("rd/torrents?limit=100&page=1"));
}

TEST(a_list_read_whole_in_the_background_replaces_the_held_one_and_counts_what_changed) {
	SourceList live = loaded(Source::Torrents, page_of(range(30, 21)));
	const uint32_t version = live.version;
	Refreshed r = live.adopt(loaded(Source::Torrents, page_of(range(30, 21))));
	CHECK(!r.different());
	CHECK_EQ(live.version, version);   // nothing was touched
	// 40 and 39 are new, 30 and 29 are gone, 25 changed
	std::vector<int> ids = {40, 39};
	for (int id : range(28, 21))
		ids.push_back(id);
	r = live.adopt(loaded(Source::Torrents, page_of(ids, {{25, 7}})));
	CHECK_EQ(r.added, size_t(2));
	CHECK_EQ(r.removed, size_t(2));
	CHECK_EQ(r.changed, size_t(1));
	CHECK_EQ(r.news, size_t(2));
	CHECK_EQ(live.items.size(), size_t(10));
	CHECK_EQ(live.items[0].id, std::string("40"));
	CHECK_EQ(live.items.back().id, std::string("21"));
	CHECK(live.version != version);
}

TEST(a_repeated_page_is_called_out_and_a_failure_keeps_what_was_loaded) {
	SourceList l(Source::Torrents);
	l.begin(false, false);
	l.finish(l.version, ok(torbox_page(1, 250)));
	l.begin(false, true);
	l.finish(l.version, ok(torbox_page(1, 250))); // the same ids again
	CHECK(l.complete);
	CHECK(l.error.find("repeated a page") != std::string::npos);
	CHECK_EQ(l.items.size(), size_t(250));
	// a failed page keeps the entries and is not complete
	SourceList m(Source::Torrents);
	m.begin(false, false);
	m.finish(m.version, ok(torbox_page(1, 250)));
	m.begin(false, true);
	CHECK(m.finish(m.version, failed("The service did not answer")));
	CHECK(!m.complete && m.error == "The service did not answer" && m.items.size() == 250 && !m.loading);
	// and a retry of the next page works
	CHECK(m.begin(false, true).has_value());
}

namespace {
Reply too_large_reply() {
	Reply r = failed("The service's answer is too large");
	r.status = 0;
	r.too_large = true;
	return r;
}
} // namespace

TEST(a_page_that_is_too_large_is_asked_for_again_at_half_the_size_down_to_31) {
	SourceList l(Source::Torrents);
	std::optional<Request> r = l.begin(false, false);
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=250&offset=0"));
	l.finish(l.version, ok(torbox_page(1, 250)));
	r = l.begin(false, true);
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=250&offset=250"));
	const uint32_t asked = l.version;
	// too large: nothing is shown as failed, the same place is asked for again at half the size
	CHECK(l.finish(asked, too_large_reply()));
	CHECK(l.retrying() && l.loading && l.error.empty());
	r = l.retry();
	CHECK(r.has_value() && !l.retrying());
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=125&offset=250"));
	CHECK(l.version != asked && !l.finish(asked, ok(torbox_page(251, 250))));   // the answer of the first ask is spent
	// 125, then 62, then 31; 31 that is still too large is a failure like any other
	l.finish(l.version, too_large_reply());
	CHECK_EQ(l.retry()->path, std::string("list?kind=torrents&limit=62&offset=250"));
	l.finish(l.version, too_large_reply());
	CHECK_EQ(l.retry()->path, std::string("list?kind=torrents&limit=31&offset=250"));
	CHECK(l.finish(l.version, too_large_reply()));
	CHECK(!l.retrying() && !l.loading && l.error == "The service's answer is too large" && l.items.size() == 250);
	// what is held stays, and the page that failed is asked for again at the size it ended at
	r = l.begin(false, true);
	CHECK_EQ(r->path, std::string("list?kind=torrents&limit=31&offset=250"));
	// a page that fits goes on at that size: the offset is where the rows end, and a short page is the end
	CHECK(l.finish(l.version, ok(torbox_page(251, 31))));
	CHECK(!l.complete && l.items.size() == 281);
	CHECK_EQ(l.begin(false, true)->path, std::string("list?kind=torrents&limit=31&offset=281"));
	CHECK(l.finish(l.version, ok(torbox_page(282, 5))));
	CHECK(l.complete && l.items.size() == 286);
	// a fresh load asks for the full page again
	CHECK_EQ(l.begin(true, false)->path, std::string("list?kind=torrents&limit=250&offset=0&fresh=1"));
	// a page too large at the very start is asked for again fresh, and replaces what was held
	l.finish(l.version, too_large_reply());
	CHECK_EQ(l.retry()->path, std::string("list?kind=torrents&limit=125&offset=0&fresh=1"));
	CHECK(l.finish(l.version, ok(torbox_page(1, 125))));
	CHECK(l.items.size() == 125 && !l.complete);
}

TEST(real_debrid_asks_for_the_same_rows_again_in_smaller_pages_without_a_gap_or_a_repeat) {
	auto rows = [](int from, int n, int total) {
		std::string s = "{\"ok\":true,\"total\":" + std::to_string(total) + ",\"data\":[";
		for (int i = 0; i < n; i++)
			s += std::string(i ? "," : "") + "{\"id\":\"T" + std::to_string(from + i) + "\",\"filename\":\"f\",\"status\":\"downloaded\",\"links\":[\"l\"]}";
		return s + "]}";
	};
	SourceList l(Source::RdHistory);
	CHECK_EQ(l.begin(false, false)->path, std::string("rd/downloads?limit=1000&page=1"));
	l.finish(l.version, ok(rows(0, 1000, 1300)));
	CHECK_EQ(l.begin(false, true)->path, std::string("rd/downloads?limit=1000&page=2"));
	l.finish(l.version, too_large_reply());
	CHECK_EQ(l.retry()->path, std::string("rd/downloads?limit=500&page=3"));   // the row 1000 is where page 3 of 500 starts
	l.finish(l.version, too_large_reply());
	CHECK_EQ(l.retry()->path, std::string("rd/downloads?limit=250&page=5"));
	l.finish(l.version, too_large_reply());
	CHECK_EQ(l.retry()->path, std::string("rd/downloads?limit=125&page=9"));
	l.finish(l.version, too_large_reply());
	// 62 does not divide 1000: page 17 starts at row 992, so it repeats the last 8 rows held, which change nothing
	CHECK_EQ(l.retry()->path, std::string("rd/downloads?limit=62&page=17"));
	CHECK(l.finish(l.version, ok(rows(992, 62, 1300))));
	CHECK(l.items.size() == 1054 && !l.complete);   // 1000 + the 54 rows that were new
	CHECK_EQ(l.begin(false, true)->path, std::string("rd/downloads?limit=62&page=18"));   // from row 1054, which page 17 ended at
	CHECK(l.finish(l.version, ok(rows(1054, 62, 1300))));
	CHECK_EQ(l.items.size(), size_t(1116));
	// a Real-Debrid page too large at 31 is a failure
	SourceList m(Source::RdHistory);
	m.begin(false, false);
	for (int i = 0; i < 5; i++) {   // 1000, 500, 250, 125, 62 -> 31
		m.finish(m.version, too_large_reply());
		CHECK(m.retrying());
		m.retry();
	}
	CHECK(m.finish(m.version, too_large_reply()) && !m.retrying() && !m.error.empty());
	// Premiumize reads in one piece: too large is just a failure
	SourceList p(Source::PmCloud);
	p.begin(false, false);
	CHECK(p.finish(p.version, too_large_reply()) && !p.retrying() && !p.error.empty());
}

TEST(an_answer_for_an_older_load_is_dropped) {
	SourceList l(Source::Torrents);
	l.begin(false, false);
	const uint32_t old = l.version;
	l.finish(old, ok(torbox_page(1, 2)));
	l.begin(true, false);
	const uint32_t newer = l.version;
	CHECK(newer != old);
	CHECK(!l.finish(old, ok(torbox_page(50, 5)))); // late answer of the first load
	CHECK(l.loading && l.items.size() == 2);
	CHECK(l.finish(newer, ok(torbox_page(1, 3))));
	CHECK_EQ(l.items.size(), size_t(3));
}

TEST(real_debrid_pages_by_number_and_total) {
	SourceList l(Source::RdTorrents);
	std::optional<Request> r = l.begin(false, false);
	CHECK_EQ(r->path, std::string("rd/torrents?limit=100&page=1"));
	// a total of 252: not done after 100
	std::string page;
	auto rows = [](int from, int n) {
		std::string s = "{\"ok\":true,\"total\":252,\"data\":[";
		for (int i = 0; i < n; i++)
			s += std::string(i ? "," : "") + "{\"id\":\"T" + std::to_string(from + i) + "\",\"filename\":\"f\",\"status\":\"downloaded\",\"links\":[\"l\"]}";
		return s + "]}";
	};
	l.finish(l.version, ok(rows(0, 100)));
	CHECK(!l.complete && l.total == 252);
	r = l.begin(false, true);
	CHECK_EQ(r->path, std::string("rd/torrents?limit=100&page=2"));
	l.finish(l.version, ok(rows(100, 100)));
	CHECK(!l.complete);
	r = l.begin(false, true);
	CHECK_EQ(r->path, std::string("rd/torrents?limit=100&page=3"));
	l.finish(l.version, ok(rows(200, 52)));
	CHECK(l.complete && l.items.size() == 252);
	// a total that is never reached: an empty page ends it with a warning, not silently
	SourceList m(Source::RdHistory);
	m.begin(false, false);
	m.finish(m.version, ok("{\"ok\":true,\"total\":500,\"data\":[]}"));
	CHECK(m.complete && m.error.find("ended before its reported total") != std::string::npos);
	// without a total a short page is the end
	SourceList n(Source::RdHistory);
	n.begin(false, false);
	CHECK_EQ(n.begin(false, false).has_value(), false);
	n.finish(n.version, ok("{\"ok\":true,\"data\":[{\"id\":\"a\",\"filename\":\"x\",\"link\":\"l\"}]}"));
	CHECK(n.complete);
	CHECK_EQ(n.items[0].key, std::string("realdebrid:rd-history:a"));
}

TEST(alldebrid_torrents_carry_their_files) {
	json::Value reply = load("ad-magnets.json");
	std::vector<Entry> v = parse_rows(Source::AdMagnets, reply);
	CHECK_EQ(v.size(), size_t(6));
	CHECK_EQ(reply_total(reply), int64_t(6));
	const Entry &pkg = *by_id(v, "56789"), &pack = *by_id(v, "56790");
	CHECK_EQ(pkg.key, std::string("alldebrid:ad-magnets:56789"));
	CHECK(pkg.provider == Provider::AllDebrid && pkg.ready && library_ready(pkg));
	CHECK_EQ(pkg.size, 3 * GB);
	CHECK_EQ(pkg.added, int64_t(1796100000000));
	CHECK(pkg.has_files && pkg.files.size() == 1);
	CHECK_EQ(pkg.files[0].link, std::string("https://alldebrid.com/f/HL0"));
	CHECK(capabilities(pkg).single_pkg && !capabilities(pkg).multiple && !capabilities(pkg).zip);
	CHECK(capabilities(pack).multiple && !capabilities(pack).single_pkg && !capabilities(pack).zip);
	CHECK_EQ(pack.files[1].job_name, std::string("PPSA08888_00-PAPERKINGDOMS000.pkg"));
	const Inventory inv = inventory_of(pack);
	CHECK(inv.known && inv.files.size() == 3);
	CHECK(by_id(v, "56791")->state == State::Busy && by_id(v, "56791")->state_text == "downloading 43%" && !library_ready(*by_id(v, "56791")));
	CHECK(by_id(v, "56792")->state == State::Failed && !library_ready(*by_id(v, "56792")));
}

TEST(an_alldebrid_torrent_without_files_offers_view_files) {
	const std::vector<Entry> v = parse_rows(Source::AdMagnets, load("ad-magnets.json"));
	const Entry &e = *by_id(v, "77001");
	CHECK(!e.has_files && library_ready(e));
	CHECK(capabilities(e).multiple && !capabilities(e).single_pkg);
	CHECK(!inventory_of(e).known);
	CHECK(!plan_download_all(e, inventory_of(e)).ok);
}

TEST(an_alldebrid_torrent_with_an_empty_file_list_is_not_listed) {
	const std::vector<Entry> v = parse_rows(Source::AdMagnets, load("ad-magnets.json"));
	CHECK(by_id(v, "56793")->has_files && !library_ready(*by_id(v, "56793")));
}

TEST(alldebrid_saved_links_are_one_file_each) {
	const std::vector<Entry> v = parse_rows(Source::AdLinks, load("ad-links.json"));
	CHECK_EQ(v.size(), size_t(2));
	CHECK_EQ(v[0].key, std::string("alldebrid:ad-links:9f86d081884c7d65"));
	CHECK_EQ(v[0].host, std::string("1fichier"));
	CHECK_EQ(v[0].size, 700 * MB);
	CHECK(library_ready(v[0]) && capabilities(v[0]).single_pkg && !capabilities(v[1]).single_pkg);
	const Plan p = plan_download_all(v[0], inventory_of(v[0]));
	CHECK(p.ok && p.jobs.size() == 1);
	CHECK(p.jobs[0].kind == "ad" && p.jobs[0].url == "https://1fichier.com/?hhhh" && p.jobs[0].name == "Hosted.Harbor.Patch.pkg" && p.jobs[0].subdir.empty());
	const Entry nolink = parse_rows(Source::AdLinks, parse("{\"data\":[{\"id\":\"z\",\"filename\":\"a\"}]}"))[0];
	CHECK(!library_ready(nolink));
}

TEST(alldebrid_lists_are_paged_like_real_debrid) {
	SourceList l(Source::AdMagnets);
	std::optional<Request> r = l.begin(false, false);
	CHECK_EQ(r->path, std::string("ad/magnets?limit=200&page=1"));
	auto rows = [](int from, int n) {
		std::string s = "{\"ok\":true,\"total\":201,\"data\":[";
		for (int i = 0; i < n; i++)
			s += std::string(i ? "," : "") + "{\"id\":\"" + std::to_string(from + i) + "\",\"filename\":\"f\",\"status\":\"downloaded\"}";
		return s + "]}";
	};
	l.finish(l.version, ok(rows(0, 200)));
	CHECK(!l.complete && l.total == 201);
	r = l.begin(false, true);
	CHECK_EQ(r->path, std::string("ad/magnets?limit=200&page=2"));
	l.finish(l.version, ok(rows(200, 1)));
	CHECK(l.complete && l.items.size() == 201);
	// a page of big packs that is more than the title reads: the same place again, half the size
	SourceList m(Source::AdMagnets);
	m.begin(false, false);
	Reply big = failed("too large");
	big.too_large = true;
	m.finish(m.version, big);
	CHECK_EQ(m.retry()->path, std::string("ad/magnets?limit=100&page=1"));
	SourceList n(Source::AdLinks);
	CHECK_EQ(n.begin(false, false)->path, std::string("ad/links?limit=200&page=1"));
	CHECK(newest_first(Source::AdMagnets) && newest_first(Source::AdLinks));
	CHECK(sources_of(Provider::AllDebrid) == (std::vector<Source>{Source::AdMagnets, Source::AdLinks}));
	CHECK(source_provider(Source::AdLinks) == Provider::AllDebrid && source_provider(Source::PmCloud) == Provider::Premiumize);
	// a light refresh reads the first page of the same list
	l.begin(true, false);
	l.finish(l.version, ok("{\"ok\":true,\"total\":1,\"data\":[{\"id\":\"1\",\"filename\":\"f\",\"status\":\"downloaded\"}]}"));
	CHECK_EQ(l.light_begin(false)->path, std::string("ad/magnets?limit=200&page=1"));
}

TEST(alldebrid_jobs_use_kind_ad) {
	const std::vector<Entry> v = parse_rows(Source::AdMagnets, load("ad-magnets.json"));
	const Entry &pack = *by_id(v, "56790");
	Plan p = plan_download_all(pack, inventory_of(pack));
	CHECK(p.ok && p.jobs.size() == 3);
	CHECK(p.jobs[0].kind == "ad" && p.jobs[0].url == "https://alldebrid.com/f/PK0" && p.jobs[0].name == "readme.txt");
	// what the torrent holds goes into a folder with its name
	CHECK_EQ(p.jobs[0].subdir, std::string("Paper Kingdoms Collection"));
	CHECK_EQ(p.jobs[2].subdir, std::string("Paper Kingdoms Collection/Extras/art"));
	CHECK_EQ(p.size, int64_t(2048 + 9122611200 + 4192256));
	// unless every file is in a folder of that name already
	const Entry &later = *by_id(v, "77001");
	const Inventory inv = inventory_from_ad_files(load("ad-files-77001.json"));
	CHECK(inv.known && inv.files.size() == 2);
	p = plan_download_all(later, inv);
	CHECK(p.ok && p.jobs[0].subdir == "Quiet.Valley.PS5" && p.jobs[1].subdir == "Quiet.Valley.PS5/extras");
	// one file goes straight into the chosen folder
	const Entry &pkg = *by_id(v, "56789");
	CHECK_EQ(plan_download_all(pkg, inventory_of(pkg)).jobs[0].subdir, std::string(""));
	const Plan i = plan_install_file(pack, inventory_of(pack), 1);
	CHECK(i.ok && i.installs.size() == 1 && i.installs[0].kind == "ad" && i.installs[0].url == "https://alldebrid.com/f/PK1");
	CHECK(!plan_install_file(pack, inventory_of(pack), 0).ok);
}

TEST(an_alldebrid_file_without_a_link_is_refused) {
	const std::vector<Entry> v = parse_rows(Source::AdMagnets, load("ad-magnets.json"));
	const Entry &pack = *by_id(v, "56790");
	Inventory inv = inventory_of(pack);
	inv.files[1].link.clear();
	CHECK_EQ(plan_download_file(pack, inv, 1).why, std::string("AllDebrid has no link for this file."));
	CHECK_EQ(plan_install_file(pack, inv, 1).why, std::string("AllDebrid has no link for this file."));
	CHECK_EQ(plan_download_all(pack, inv).jobs.size(), size_t(2));
}

TEST(premiumize_lists_load_in_one_piece) {
	SourceList c(Source::PmCloud), t(Source::PmTransfers);
	CHECK_EQ(c.begin(false, false)->path, std::string("pm/folder"));
	CHECK_EQ(t.begin(false, false)->path, std::string("pm/transfers"));
	c.finish(c.version, ok(fixture("pm-root.json")));
	t.finish(t.version, ok(fixture("pm-transfers.json")));
	CHECK(c.complete && t.complete);
	CHECK_EQ(c.items.size(), size_t(5));
	CHECK(!c.wants(false, true)); // no more pages
}

// ---------- groups ----------

TEST(a_group_is_read_folder_by_folder_and_flattened) {
	GroupCollector g("fAurora");
	std::string id;
	CHECK(g.next(id) && id == "fAurora");
	CHECK(!g.next(id)); // one read at a time
	g.accept(load("pm-folder-fAurora.json"));
	CHECK(g.state() == GroupCollector::State::Working);
	CHECK(g.next(id) && id == "fAuroraDLC");
	g.accept(load("pm-folder-fAuroraDLC.json"));
	CHECK(g.state() == GroupCollector::State::Done);
	const GroupInfo &info = g.info();
	CHECK_EQ(info.count, 4);
	CHECK_EQ(info.total, 15 * GB + 2 * GB + 800 * MB + 650 * MB);
	// sorted by path, with the provider-side folder as a prefix
	CHECK_EQ(info.files[0].path, std::string("Aurora.Chronicles.base.pkg"));
	CHECK_EQ(info.files[1].path, std::string("Aurora.Chronicles.update.pkg"));
	CHECK_EQ(info.files[2].path, std::string("DLC/DLC.Pack.01.pkg"));
	CHECK_EQ(info.files[2].job_name, std::string("DLC.Pack.01.pkg"));
	CHECK_EQ(info.container_ids.size(), size_t(2));
	// an empty group is done with no files and a total of zero
	GroupCollector e("fEmpty");
	e.next(id);
	e.accept(load("pm-folder-fEmpty.json"));
	CHECK(e.state() == GroupCollector::State::Done && e.info().count == 0 && e.info().total == 0);
}

TEST(a_group_with_an_unknown_file_size_has_no_total) {
	GroupCollector g("r");
	std::string id;
	g.next(id);
	g.accept(parse("{\"files\":[{\"id\":\"a\",\"name\":\"a\",\"size\":5},{\"id\":\"b\",\"name\":\"b\",\"size\":null}]}"));
	CHECK(g.state() == GroupCollector::State::Done);
	CHECK(g.info().total == kUnknown && g.info().count == 2);
}

TEST(a_group_stops_on_a_repeated_folder_and_on_its_limits) {
	std::string id;
	GroupCollector loop("a");
	loop.next(id);
	loop.accept(parse("{\"files\":[],\"folders\":[{\"id\":\"b\",\"name\":\"b\"}]}"));
	loop.next(id);
	loop.accept(parse("{\"files\":[],\"folders\":[{\"id\":\"a\",\"name\":\"a\"}]}")); // points back to the first
	CHECK(!loop.next(id));
	CHECK(loop.state() == GroupCollector::State::Failed);
	CHECK(loop.error().find("repeated a file group") != std::string::npos);

	GroupCollector wide("r", {2, 50000});
	wide.next(id);
	wide.accept(parse("{\"files\":[],\"folders\":[{\"id\":\"x\",\"name\":\"x\"},{\"id\":\"y\",\"name\":\"y\"}]}"));
	CHECK(wide.next(id) && id == "x"); // depth first, in the provider's order
	wide.accept(parse("{\"files\":[]}"));
	CHECK(!wide.next(id)); // the third folder is over the limit of two
	CHECK(wide.state() == GroupCollector::State::Failed && wide.error().find("too large") != std::string::npos);

	GroupCollector many("r", {2048, 2});
	many.next(id);
	many.accept(parse("{\"files\":[{\"id\":\"1\",\"name\":\"1\"},{\"id\":\"2\",\"name\":\"2\"},{\"id\":\"3\",\"name\":\"3\"}]}"));
	CHECK(many.state() == GroupCollector::State::Failed && many.error().find("too large") != std::string::npos);

	GroupCollector failing("r");
	failing.next(id);
	failing.fail("Premiumize did not answer");
	CHECK(failing.state() == GroupCollector::State::Failed && failing.error() == "Premiumize did not answer");
	// a file listed twice counts once
	GroupCollector dup("r");
	dup.next(id);
	dup.accept(parse("{\"files\":[{\"id\":\"d\",\"name\":\"one.bin\",\"size\":4},{\"id\":\"d\",\"name\":\"one.bin\",\"size\":4}]}"));
	CHECK(dup.info().count == 1 && dup.info().total == 4);
}

// ---------- plans ----------

TEST(download_all_keeps_a_torbox_items_folders) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	const Entry &e = *by_id(v, "1001");
	Plan p = plan_download_all(e, inventory_of(e));
	CHECK(p.ok && p.kind == Plan::Kind::Download);
	CHECK_EQ(p.jobs.size(), size_t(3));
	CHECK_EQ(p.jobs[0].kind, std::string("torrents"));
	CHECK_EQ(p.jobs[0].id, std::string("1001"));
	CHECK_EQ(p.jobs[0].file_id, std::string("1"));
	CHECK_EQ(p.jobs[0].subdir, e.name); // the folder the provider gave
	CHECK_EQ(p.jobs[1].subdir, e.name + "/update");
	CHECK_EQ(p.jobs[0].size, 21 * GB);
	CHECK_EQ(p.size, 21 * GB + (1 * GB + 300 * MB) + 2048);
	// a file with no folder of its own goes under the item's name
	Entry flat = e;
	flat.files[2].path = "readme.nfo";
	CHECK_EQ(plan_download_all(flat, inventory_of(flat)).jobs[2].subdir, e.name);
	// one file: no folders asked of the destination
	Plan one = plan_download_file(e, inventory_of(e), 1);
	CHECK(one.ok && one.jobs.size() == 1 && one.jobs[0].subdir.empty() && one.jobs[0].file_id == "2");
	CHECK(!plan_download_file(e, inventory_of(e), 9).ok);
	// as one ZIP
	Plan zip = plan_zip(e);
	CHECK(zip.ok && zip.zip && zip.jobs.size() == 1 && zip.jobs[0].file_id.empty());
	CHECK_EQ(zip.jobs[0].name, e.name + ".zip");
	// an unknown size is sent as zero, not as -1
	const Entry &mystery = *by_id(v, "1005");
	CHECK_EQ(plan_download_all(mystery, inventory_of(mystery)).jobs[0].size, int64_t(0));
	CHECK(plan_download_all(mystery, inventory_of(mystery)).size == kUnknown);
}

TEST(install_is_only_for_pkg_files) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	const Entry &e = *by_id(v, "1001");
	Plan pkg = plan_install_file(e, inventory_of(e), 0);
	CHECK(pkg.ok && pkg.kind == Plan::Kind::Install);
	CHECK_EQ(pkg.installs[0].kind, std::string("torrents"));
	CHECK_EQ(pkg.installs[0].id, std::string("1001"));
	CHECK_EQ(pkg.installs[0].file_id, std::string("1"));
	CHECK(!plan_install_file(e, inventory_of(e), 2).ok); // readme.nfo
	// Real-Debrid installs by link, Premiumize by file id
	std::vector<Entry> rd = parse_rows(Source::RdTorrents, load("rd-torrents.json"));
	Inventory info = inventory_from_rd_info(load("rd-info-RDT1ABC.json"));
	Plan rdp = plan_install_file(rd[0], info, 0);
	CHECK(rdp.ok && rdp.installs[0].kind == "rd" && rdp.installs[0].url == "https://real-debrid.com/d/AAAA1");
	Plan link = plan_install_link(rd[1], Inventory{.links = {"https://real-debrid.com/d/BBBB1"}}, 0);
	CHECK(link.ok && link.installs[0].url == "https://real-debrid.com/d/BBBB1" && link.installs[0].name == "Garden.Tales.v1.3.PS4.PKG");
	std::vector<Entry> pm = parse_rows(Source::PmCloud, load("pm-root.json"));
	Plan pmp = plan_install_file(pm[3], inventory_of(pm[3]), 0);
	CHECK(pmp.ok && pmp.installs[0].kind == "pmfile" && pmp.installs[0].url == "pmA");
	CHECK(!plan_install_file(pm[4], inventory_of(pm[4]), 0).ok); // Setup.Guide.pdf
}

// "Install*|Download|As one ZIP": the buttons in order, * the main one, (...) one that cannot be pressed yet
static std::string buttons(const Entry &e, const Inventory &inv) {
	std::string s;
	for (const ActSpec &a : library_actions(e, inv))
		s += (s.empty() ? "" : "|") + (a.enabled ? a.label : "(" + a.label + ")") + (a.primary ? "*" : "");
	return s;
}

TEST(install_is_the_main_button_for_packages) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	const Entry &single = *by_id(v, "1002");
	CHECK_EQ(buttons(single, inventory_of(single)), std::string("Install*|Download"));
	std::vector<Entry> pm = parse_rows(Source::PmCloud, load("pm-root.json"));
	CHECK_EQ(buttons(pm[3], inventory_of(pm[3])), std::string("Install*|Download"));
	CHECK_EQ(buttons(pm[4], inventory_of(pm[4])), std::string("Download*"));   // Setup.Guide.pdf
	// several files: Install all only when every one of them is a package
	const Entry &mixed = *by_id(v, "1001");
	CHECK_EQ(buttons(mixed, inventory_of(mixed)), std::string("Download all*|As one ZIP"));
	Entry all = mixed;
	all.files[2].path = all.files[2].label = all.files[2].job_name = "DLC.pkg";
	CHECK_EQ(buttons(all, inventory_of(all)), std::string("Install all*|Download all|As one ZIP"));
	// Real-Debrid has no ZIP; a torrent whose links have no file names cannot be told
	std::vector<Entry> rd = parse_rows(Source::RdTorrents, load("rd-torrents.json"));
	Inventory info = inventory_from_rd_info(load("rd-info-RDT1ABC.json"));
	for (FileEntry &f : info.files)
		f.path = f.job_name = "a.pkg";
	CHECK_EQ(buttons(rd[0], info), std::string("Install all*|Download all"));
	Inventory packed;
	packed.known = true;
	packed.paired = false;
	packed.links = {"l1", "l2"};
	CHECK_EQ(buttons(rd[0], packed), std::string("Download all*"));
	// a group that holds one package is one install
	info.files.resize(1);
	CHECK_EQ(buttons(rd[0], info), std::string("Install*|Download all"));
	// nothing to install or download before the files are known; a failed list can be asked again
	Inventory loading;
	loading.loading = true;
	CHECK_EQ(buttons(rd[0], loading), std::string("(Download all)*"));
	CHECK_EQ(buttons(rd[0], Inventory{}), std::string("(Download all)*"));
	Inventory failed_inv;
	failed_inv.error = "no answer";
	CHECK_EQ(buttons(rd[0], failed_inv), std::string("Try again*"));
}

TEST(install_all_takes_every_package) {
	std::vector<Entry> v = parse_rows(Source::Torrents, load("torbox-torrents.json"));
	Entry e = *by_id(v, "1001");
	CHECK(!plan_install_all(e, inventory_of(e)).ok);   // readme.nfo is among them
	e.files[2].path = e.files[2].job_name = "DLC.pkg";
	Plan p = plan_install_all(e, inventory_of(e));
	CHECK(p.ok && p.kind == Plan::Kind::Install);
	CHECK_EQ(p.installs.size(), size_t(3));
	CHECK_EQ(p.files, 3);
	CHECK_EQ(p.title, e.name);
	CHECK_EQ(p.size, 21 * GB + (1 * GB + 300 * MB) + 2048);
	CHECK(p.installs[2].file_id == "3" && p.installs[2].name == "DLC.pkg" && p.installs[2].accept.empty());
	CHECK(!plan_install_all(e, Inventory{}).ok);
}

// ---------- installing: every package is checked, the player is asked once, then they go ----------

static Reply reply_of(int status, const std::string &body) {
	HttpResponse r;
	r.connected = true;
	r.status = status;
	r.body = body;
	return interpret(r);
}
static std::string checked(const std::string &kind, const std::string &title, const std::string &questions = "", const std::string &refuse = "null") {
	return "{\"ok\":true,\"title\":\"\",\"title_id\":\"" + title + "\",\"kind\":\"" + kind + "\",\"size\":1,\"refuse\":" + refuse + ",\"questions\":[" + questions + "]}";
}
static const std::string kOlder = "{\"code\":\"older\",\"text\":\"Version 02.000 is installed.\"}";
static const std::string kNoBase = "{\"code\":\"base_missing\",\"text\":\"Install the base game first.\"}";
static const std::string kBroken = "{\"code\":\"not_a_package\",\"text\":\"This file is not a whole package.\"}";
static const std::string kAdded = "{\"ok\":true,\"token\":\"0\",\"state\":\"waiting\"}";

static std::vector<InstallSpec> three() {
	std::vector<InstallSpec> v(3);
	for (int i = 0; i < 3; i++)
		v[static_cast<size_t>(i)] = {"rd", "u" + std::to_string(i), "", "", std::string(1, static_cast<char>('a' + i)) + ".pkg", ""};
	return v;
}
// "install/check u0" or "install u0 older": what the run sends now; "" when it waits or is finished
static std::string sent(InstallRun &run) {
	std::optional<Request> r = run.next();
	if (!r)
		return "";
	std::string s = r->path;
	for (const auto &[name, value] : r->form)
		if (name == "url" || name == "accept")
			s += " " + value;
	return s;
}

TEST(an_install_run_checks_all_asks_once_and_then_installs) {
	InstallRun run(three());
	CHECK(run.checking() && !run.ready());
	CHECK_EQ(sent(run), std::string("install/check u0"));
	CHECK_EQ(sent(run), std::string(""));   // one request at a time
	run.accept(reply_of(200, checked("base", "PPSA00001")));
	CHECK_EQ(sent(run), std::string("install/check u1"));
	run.accept(reply_of(200, checked("base", "PPSA00002", kOlder)));
	CHECK(run.checking());
	CHECK_EQ(sent(run), std::string("install/check u2"));
	run.accept(reply_of(200, checked("base", "PPSA00003")));
	// it stops for the player
	CHECK(!run.checking() && run.ready() && !run.done());
	CHECK_EQ(sent(run), std::string(""));
	CHECK_EQ(run.notes().size(), size_t(1));
	CHECK_EQ(run.notes()[0], std::string("b.pkg: Version 02.000 is installed."));
	run.go();
	CHECK_EQ(sent(run), std::string("install u0"));
	run.accept(reply_of(200, kAdded));
	CHECK_EQ(sent(run), std::string("install u1 older"));
	run.accept(reply_of(200, kAdded));
	CHECK_EQ(sent(run), std::string("install u2"));
	run.accept(reply_of(200, kAdded));
	CHECK_EQ(sent(run), std::string(""));
	CHECK(run.done() && run.succeeded());
	CHECK_EQ(run.result(), std::string("3 packages added. Progress shows in Install."));
}

TEST(an_install_run_names_nothing_when_there_is_one_file) {
	InstallRun run({three()[0]});
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00001", kOlder + ",{\"code\":\"space\",\"text\":\"About 5 GB is needed.\"}")));
	CHECK_EQ(run.notes().size(), size_t(2));
	CHECK_EQ(run.notes()[0], std::string("Version 02.000 is installed."));
	run.go();
	CHECK_EQ(sent(run), std::string("install u0 older,space"));
	run.accept(reply_of(200, kAdded));
	sent(run);
	CHECK_EQ(run.result(), std::string("Installing a.pkg on the PS5. Progress shows in Install."));
}

// The dialog starts on Install, and moves to the safe button when yes means more than "install it"
TEST(an_install_run_says_whether_there_is_something_to_answer) {
	const auto asks = [](const std::string &questions, const std::string &refuse = "null") {
		InstallRun run({three()[0]});
		sent(run);
		CHECK(!run.asks());   // nothing is known yet
		run.accept(reply_of(200, checked("base", "PPSA00001", questions, refuse)));
		return run.asks();
	};
	CHECK(!asks(""));
	CHECK(asks(kOlder));
	CHECK(!asks("", kBroken));   // refused: there is nothing to say yes to
	// one of several is enough, unless that one is left out
	InstallRun run({three()[0], three()[1]});
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00001")));
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00002", kOlder)));
	CHECK(run.asks());
	run.go();
	CHECK(!run.asks());   // it was answered
}

TEST(an_install_run_leaves_out_what_is_refused) {
	InstallRun run(three());
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00001")));
	sent(run);
	run.accept(reply_of(200, checked("", "", "", kBroken)));
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00003")));
	CHECK(run.ready());
	CHECK_EQ(run.notes()[0], std::string("b.pkg: This file is not a whole package."));
	run.go();
	CHECK_EQ(sent(run), std::string("install u0"));
	run.accept(reply_of(200, kAdded));
	CHECK_EQ(sent(run), std::string("install u2"));
	run.accept(reply_of(200, kAdded));
	sent(run);
	CHECK(run.done() && !run.succeeded() && run.partial());
	CHECK_EQ(run.result(), std::string("2 packages added, 1 left out"));
}

TEST(an_install_run_with_nothing_to_install_sends_nothing) {
	InstallRun run(three());
	for (int i = 0; i < 3; i++) {
		sent(run);
		// a link that does not work is an answer about that file, not the end
		run.accept(i == 1 ? reply_of(400, "{\"ok\":false,\"error\":\"The link is dead.\"}") : reply_of(200, checked("", "", "", kBroken)));
	}
	CHECK(!run.checking() && !run.ready());
	CHECK_EQ(run.notes().size(), size_t(3));
	CHECK_EQ(run.notes()[1], std::string("b.pkg: The link is dead."));
	run.go();
	CHECK_EQ(sent(run), std::string(""));
}

TEST(an_install_run_sends_the_base_game_first) {
	// the update and the DLC come before their game in the list; without it each would be refused
	InstallRun run(three());
	sent(run);
	run.accept(reply_of(200, checked("patch", "PPSA00001", "", kNoBase)));
	sent(run);
	run.accept(reply_of(200, checked("dlc", "PPSA00009", "", kNoBase)));   // of another game: stays refused
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00001")));
	CHECK(run.ready());
	CHECK_EQ(run.notes().size(), size_t(1));
	CHECK_EQ(run.notes()[0], std::string("b.pkg: Install the base game first."));
	run.go();
	CHECK_EQ(sent(run), std::string("install u2"));
	run.accept(reply_of(200, kAdded));
	CHECK_EQ(sent(run), std::string("install u0"));
	run.accept(reply_of(200, kAdded));
	sent(run);
	CHECK_EQ(run.result(), std::string("2 packages added, 1 left out"));
	// a base that is refused itself takes nothing along
	std::vector<InstallSpec> two = three();
	two.resize(2);
	InstallRun lone(two);
	sent(lone);
	lone.accept(reply_of(200, checked("patch", "PPSA00001", "", kNoBase)));
	sent(lone);
	lone.accept(reply_of(200, checked("base", "PPSA00001", "", kBroken)));
	CHECK(!lone.ready());
	CHECK_EQ(lone.notes().size(), size_t(2));
}

TEST(an_install_run_stops_when_the_installer_is_not_there) {
	const std::string why = "The payload loader (port 9021) is not running. Start it, or download the file instead.";
	InstallRun run(three());
	for (int i = 0; i < 3; i++) {
		sent(run);
		run.accept(reply_of(200, checked("base", "PPSA0000" + std::to_string(i))));
	}
	run.go();
	sent(run);
	run.accept(reply_of(200, kAdded));
	sent(run);
	run.accept(reply_of(503, "{\"ok\":false,\"code\":\"no_helper\",\"error\":\"" + why + "\"}"));
	CHECK_EQ(sent(run), std::string(""));
	CHECK(run.done() && run.stopped() && run.no_helper() && !run.succeeded());
	CHECK_EQ(run.result(), why);
	// Try again goes on with what is left
	run.retry();
	CHECK(!run.done());
	CHECK_EQ(sent(run), std::string("install u1"));
	run.accept(reply_of(200, kAdded));
	CHECK_EQ(sent(run), std::string("install u2"));
	run.accept(reply_of(200, kAdded));
	sent(run);
	CHECK(run.succeeded());
	// no service at all: the same, while checking too, but a download would not help then
	InstallRun gone(three());
	sent(gone);
	Reply none;
	none.unreachable = true;
	none.error = "Debrid Manager's service does not answer.";
	gone.accept(none);
	CHECK(gone.done() && gone.stopped() && !gone.no_helper() && !gone.checking());
	CHECK_EQ(gone.result(), none.error);
	gone.retry();
	CHECK(gone.checking());
	CHECK_EQ(sent(gone), std::string("install/check u0"));
}

TEST(an_install_the_service_refuses_after_all_is_left_out) {
	InstallRun run({three()[0]});
	sent(run);
	run.accept(reply_of(200, checked("base", "PPSA00001")));
	run.go();
	sent(run);
	run.accept(reply_of(409, "{\"ok\":false,\"code\":\"in_list\",\"needs_confirmation\":false,\"error\":\"This package is already in the list.\"}"));
	sent(run);
	CHECK(run.done() && !run.stopped() && !run.succeeded() && !run.partial());
	CHECK_EQ(run.result(), std::string("Not started: This package is already in the list."));
}

TEST(real_debrid_downloads_pair_files_with_links_and_folders) {
	std::vector<Entry> rd = parse_rows(Source::RdTorrents, load("rd-torrents.json"));
	// the files are not known until the details are read
	CHECK(!plan_download_all(rd[0], Inventory{}).ok);
	Inventory info = inventory_from_rd_info(load("rd-info-RDT1ABC.json"));
	CHECK(info.known && info.paired && info.files.size() == 2 && info.top == "Lunar.Outpost.Deluxe.PS5");
	Plan p = plan_download_all(rd[0], info);
	CHECK(p.ok && p.jobs.size() == 2);
	CHECK_EQ(p.jobs[0].kind, std::string("rd"));
	CHECK_EQ(p.jobs[0].url, std::string("https://real-debrid.com/d/AAAA1"));
	CHECK_EQ(p.jobs[0].name, std::string("PPSA09999_00-LUNAROUTPOST000.pkg"));
	CHECK_EQ(p.jobs[0].subdir, std::string("Lunar.Outpost.Deluxe.PS5")); // the paths start with the torrent's own folder: it is not added twice
	CHECK_EQ(p.jobs[1].subdir, std::string("Lunar.Outpost.Deluxe.PS5/extras"));
	// paths that do not start with it get it in front
	Inventory loose = info;
	loose.files[0].path = "disc/a.pkg";
	loose.files[1].path = "b.pkg";
	Plan q = plan_download_all(rd[0], loose);
	CHECK_EQ(q.jobs[0].subdir, std::string("Lunar.Outpost.Deluxe.PS5/disc"));
	CHECK_EQ(q.jobs[1].subdir, std::string("Lunar.Outpost.Deluxe.PS5"));
	// a single file keeps its own directory only
	Inventory single = inventory_from_rd_info(load("rd-info-RDT2DEF.json"));
	CHECK_EQ(single.files[0].path, std::string("Garden.Tales.v1.3.PS4.PKG")); // the leading / is dropped
	CHECK_EQ(plan_download_all(rd[1], single).jobs[0].subdir, std::string(""));
	// links that could not be paired with a file: one job per link, in the torrent's folder
	Inventory packed;
	packed.known = true;
	packed.paired = false;
	packed.top = "Packed";
	packed.links = {"l1", "l2"};
	Plan r = plan_download_all(rd[0], packed);
	CHECK(r.ok && r.jobs.size() == 2 && r.jobs[1].url == "l2" && r.jobs[1].subdir == "Packed" && r.jobs[1].name.empty());
	CHECK(plan_download_link(rd[0], packed, 1).ok);
	CHECK(!plan_download_link(rd[0], packed, 2).ok);
	// history: one download of its link, named by the history entry
	std::vector<Entry> h = parse_rows(Source::RdHistory, load("rd-downloads.json"));
	Plan hp = plan_download_all(h[0], inventory_of(h[0]));
	CHECK(hp.ok && hp.jobs.size() == 1 && hp.jobs[0].url == "https://1fichier.com/?aaaa" && hp.jobs[0].name == "Hosted.Game.Patch.pkg");
}

TEST(premiumize_download_all_needs_the_whole_file_list) {
	std::vector<Entry> pm = parse_rows(Source::PmCloud, load("pm-root.json"));
	Inventory loading;
	loading.loading = true;
	CHECK(!plan_download_all(pm[0], loading).ok);
	Inventory failed_inv;
	failed_inv.error = "Premiumize did not answer";
	Plan nope = plan_download_all(pm[0], failed_inv);
	CHECK(!nope.ok && nope.why.find("could not be loaded") != std::string::npos);
	GroupCollector g("fAurora");
	std::string id;
	g.next(id);
	g.accept(load("pm-folder-fAurora.json"));
	g.next(id);
	g.accept(load("pm-folder-fAuroraDLC.json"));
	Plan p = plan_download_all(pm[0], inventory_from_group(g.info()));
	CHECK(p.ok && p.jobs.size() == 4);
	CHECK_EQ(p.jobs[0].kind, std::string("pmfile"));
	CHECK_EQ(p.jobs[0].url, std::string("pm1"));
	CHECK_EQ(p.jobs[0].subdir, pm[0].name); // the item's name, then the provider folder inside it
	CHECK_EQ(p.jobs[2].subdir, pm[0].name + "/DLC");
	CHECK_EQ(p.jobs[2].name, std::string("DLC.Pack.01.pkg"));
	CHECK_EQ(p.size, g.info().total);
	// an empty group has nothing to download
	GroupCollector empty("fEmpty");
	empty.next(id);
	empty.accept(load("pm-folder-fEmpty.json"));
	CHECK(!plan_download_all(pm[2], inventory_from_group(empty.info())).ok);
	// a single cloud file
	Plan one = plan_download_all(pm[3], inventory_of(pm[3]));
	CHECK(one.ok && one.jobs.size() == 1 && one.jobs[0].url == "pmA" && one.jobs[0].subdir.empty());
}

// ---------- queuing ----------

TEST(a_queue_run_checks_space_then_posts_each_download) {
	std::vector<DownloadSpec> jobs(2);
	jobs[0].kind = "torrents";
	jobs[0].id = "1";
	jobs[0].name = "a.pkg";
	jobs[0].size = 100;
	jobs[1].kind = "torrents";
	jobs[1].id = "1";
	jobs[1].name = "b.zip";
	jobs[1].size = 50;
	QueueRun run(jobs, "/data/dl");
	std::optional<Request> r = run.next();
	CHECK(r && !r->post);
	// archives are counted apart, with how many files there are and the biggest one (cluster rounding, FAT32), and the other drives
	CHECK_EQ(r->path, std::string("space?folder=%2Fdata%2Fdl&need=150&archive=50&files=2&largest=100&drives=1"));
	CHECK(!run.next()); // waiting for the answer
	run.accept(ok("{\"ok\":true,\"free\":1000,\"need\":150,\"fits\":true}"));
	r = run.next();
	CHECK(r && r->post && r->path == "download");
	bool folder_sent = false;
	for (auto &f : r->form)
		if (f.first == "folder" && f.second == "/data/dl")
			folder_sent = true;
	CHECK(folder_sent);
	run.accept(ok("{\"ok\":true,\"id\":1}"));
	r = run.next();
	CHECK(r.has_value());
	run.accept(ok("{\"ok\":true,\"id\":2}"));
	CHECK(!run.next() && run.done());
	CHECK(run.succeeded() && run.queued() == 2);
	CHECK_EQ(run.message(), std::string("Queued 2 downloads to /data/dl"));
}

TEST(a_queue_run_that_does_not_fit_queues_nothing) {
	std::vector<DownloadSpec> jobs(1);
	jobs[0].kind = "pmfile";
	jobs[0].url = "x";
	jobs[0].size = 5 * GB;
	QueueRun run(jobs, "/data/dl");
	run.next();
	run.accept(ok("{\"ok\":true,\"free\":1073741824,\"need\":5368709120,\"fits\":false}"));
	CHECK(!run.next() && run.done());
	CHECK(run.queued() == 0 && run.no_space() && !run.succeeded());
	CHECK_EQ(run.message(), std::string("Not queued. Not enough space in /data/dl: needs 5.0 GB, 1.0 GB free."));
}

TEST(a_queue_run_stops_at_the_first_download_that_does_not_fit) {
	std::vector<DownloadSpec> jobs(3);
	for (DownloadSpec &j : jobs) {
		j.kind = "pmfile";
		j.url = "x";
	}
	QueueRun run(jobs, "/mnt/usb0/dl"); // no sizes known: no space check, the service checks each one
	std::optional<Request> r = run.next();
	CHECK(r && r->path == "download");
	run.accept(ok("{\"ok\":true,\"id\":1}"));
	run.next();
	Reply nospace;
	nospace.status = 507;
	nospace.nospace = true;
	nospace.error = "Not enough free space (need 4.0 GB, have 1.0 GB)";
	run.accept(nospace);
	// not given up on: it asks where the rest could go (the jobs from the one that did not fit on) and ends with that answer
	std::optional<Request> where = run.next();
	CHECK(where && !where->post && where->path.find("space?folder=%2Fmnt%2Fusb0%2Fdl") == 0 && where->path.find("&drives=1") != std::string::npos);
	run.accept(ok("{\"ok\":true,\"free\":1000,\"free_now\":2000,\"need\":9,\"fits\":false,\"why\":\"space\",\"root\":\"/mnt/usb0\","
	              "\"drives\":[{\"root\":\"/data\",\"folder\":\"/data/dl\",\"free\":9000,\"need\":9,\"fits\":true}]}"));
	CHECK(!run.next() && run.done());
	CHECK(run.queued() == 1 && run.partial() && run.no_space() && run.blocked());
	CHECK(run.message().find("Queued 1; the rest did not fit.") == 0);
	CHECK_EQ(run.rest().size(), size_t(2));   // the one that did not fit and the one after it
	CHECK_EQ(run.offer().choices.size(), size_t(1));
}

TEST(a_queue_run_that_does_not_fit_is_blocked_and_offers_the_drives_that_do) {
	std::vector<DownloadSpec> jobs(2);
	jobs[0].kind = "pmfile";
	jobs[0].url = "a";
	jobs[0].size = 5 * GB;
	jobs[1].kind = "pmfile";
	jobs[1].url = "b";
	jobs[1].size = 6 * GB;
	QueueRun run(jobs, "/data/dl");
	run.next();
	run.accept(ok("{\"ok\":true,\"free\":1073741824,\"free_now\":2147483648,\"pending\":1073741824,\"need\":11811160064,\"fits\":false,\"why\":\"space\","
	              "\"fat32\":false,\"cluster\":4096,\"root\":\"/data\",\"drives\":["
	              "{\"root\":\"/mnt/usb0\",\"folder\":\"/mnt/usb0/dl\",\"free\":107374182400,\"need\":11811160064,\"fits\":true},"
	              "{\"root\":\"/mnt/usb1\",\"folder\":\"/mnt/usb1/dl\",\"free\":10737418240,\"need\":11811160064,\"fits\":false},"
	              "{\"root\":\"/mnt/ext0\",\"folder\":\"/mnt/ext0/dl\",\"free\":214748364800,\"need\":11811160064,\"fits\":true}]}"));
	CHECK(!run.next() && run.done());
	CHECK(run.blocked() && run.queued() == 0 && !run.succeeded());
	CHECK_EQ(run.rest().size(), size_t(2));   // nothing was queued: all of it is left
	// the offer says what is needed and what is there, lists the drives that hold it, the roomiest first, and not the one that does not
	const SpaceOffer offer = run.offer();
	CHECK_EQ(offer.heading, std::string("Not enough space"));
	CHECK_EQ(offer.body, std::string("It needs 11.0 GB, and Internal storage has 1.0 GB free."));
	CHECK_EQ(offer.choices.size(), size_t(2));
	CHECK_EQ(offer.choices[0].label, std::string("Extended drive 0"));
	CHECK_EQ(offer.choices[0].folder, std::string("/mnt/ext0/dl"));
	CHECK_EQ(offer.choices[0].detail, std::string("200 GB free"));
	CHECK_EQ(offer.choices[1].label, std::string("USB 0"));
	CHECK(offer.none.empty());
}

TEST(a_queue_run_where_no_drive_has_room_says_how_far_off_the_roomiest_is) {
	std::vector<DownloadSpec> jobs(1);
	jobs[0].kind = "pmfile";
	jobs[0].url = "a";
	jobs[0].size = 50 * GB;
	QueueRun run(jobs, "/data/dl");
	run.next();
	run.accept(ok("{\"ok\":true,\"free\":1073741824,\"need\":53687091200,\"fits\":false,\"why\":\"space\",\"root\":\"/data\",\"drives\":["
	              "{\"root\":\"/mnt/usb0\",\"folder\":\"/mnt/usb0/dl\",\"free\":21474836480,\"need\":53687091200,\"fits\":false},"
	              "{\"root\":\"/mnt/usb1\",\"folder\":\"/mnt/usb1/dl\",\"free\":10737418240,\"need\":53687091200,\"fits\":false}]}"));
	const SpaceOffer offer = run.offer();
	CHECK(run.blocked());
	CHECK(offer.choices.empty());
	CHECK_EQ(offer.none, std::string("USB 0 has the most room and would still need 30.0 GB more."));
	// only one drive on the console: say so
	QueueRun alone(jobs, "/data/dl");
	alone.next();
	alone.accept(ok("{\"ok\":true,\"free\":1,\"need\":53687091200,\"fits\":false,\"why\":\"space\",\"root\":\"/data\",\"drives\":[]}"));
	CHECK(alone.offer().choices.empty());
	CHECK_EQ(alone.offer().none, std::string("There is no other drive to use."));
}

TEST(a_queue_run_that_a_fat32_drive_cannot_take_says_so_and_offers_the_others) {
	std::vector<DownloadSpec> jobs(1);
	jobs[0].kind = "pmfile";
	jobs[0].url = "a";
	jobs[0].size = 5 * GB;
	QueueRun run(jobs, "/mnt/usb0/dl");
	run.next();
	run.accept(ok("{\"ok\":true,\"free\":999999999999,\"need\":5368709120,\"fits\":false,\"why\":\"fat32\",\"fat32\":true,\"root\":\"/mnt/usb0\",\"drives\":["
	              "{\"root\":\"/data\",\"folder\":\"/data/dl\",\"free\":107374182400,\"need\":5368709120,\"fits\":true}]}"));
	const SpaceOffer offer = run.offer();
	CHECK_EQ(offer.heading, std::string("Too big for this drive"));
	CHECK_EQ(offer.body, std::string("USB 0 is FAT32, which cannot hold a file of 4 GB or more."));
	CHECK_EQ(offer.choices.size(), size_t(1));
	CHECK_EQ(offer.choices[0].label, std::string("Internal storage"));
}

TEST(a_failed_space_check_does_not_stop_the_downloads_and_other_failures_are_reported) {
	std::vector<DownloadSpec> jobs(2);
	jobs[0].kind = "url";
	jobs[0].url = "a";
	jobs[0].size = 10;
	jobs[1].kind = "url";
	jobs[1].url = "b";
	QueueRun run(jobs, "/data/dl");
	run.next();
	run.accept(failed("The service did not answer")); // ignored
	CHECK(run.next()->path == "download");
	run.accept(failed("A link that no longer works"));
	CHECK(run.next()->path == "download");
	run.accept(ok("{\"ok\":true,\"id\":4}"));
	CHECK(!run.next() && run.done());
	CHECK(run.queued() == 1 && run.partial() && !run.no_space());
	CHECK_EQ(run.message(), std::string("Queued 1 download to /data/dl (some failed: A link that no longer works)"));

	QueueRun none(std::vector<DownloadSpec>(1), "/d");
	none.next();
	none.accept(failed("Bad link"));
	none.next();
	CHECK(none.done() && none.message() == "Not queued: Bad link");
	QueueRun empty({}, "/d");
	CHECK(!empty.next() && empty.done() && empty.message() == "Nothing was queued.");
}

TEST(disk_images_use_the_selected_file_and_the_image_endpoint) {
	for (auto suffix : {".ffpkg", ".EXFAT", ".ffpfs", ".FfpFsc"}) {
		Entry e;
		e.id = "44";
		e.has_files = true;
		const std::string name = std::string("Example") + suffix;
		e.files.push_back({"7", "Root/" + name, name, name, 400, ""});
		auto inv = inventory_of(e);
		const auto acts = library_actions(e, inv);
		CHECK_EQ(acts.size(), size_t(2));
		CHECK(acts.front().what == ActSpec::What::InstallImage && acts.back().what == ActSpec::What::Download);
		CHECK(!plan_install_file(e, inv, 0).ok);
		auto plan = plan_image_file(e, inv, 0);
		CHECK(plan.ok && plan.installs.empty() && plan.jobs.size() == 1);
		if (!plan.ok) continue;
		auto &job = plan.jobs.front();
		CHECK_EQ(job.name, name);
		CHECK_EQ(job.file_id, "7");
		job.folder = "/mnt/usb0/data/debrid-manager/installations";
		const auto request = api::install_image(job);
		CHECK(request.post && request.path == "installs/image");
		CHECK(encode_form(request.form).find("folder=%2Fmnt%2Fusb0%2Fdata%2Fdebrid-manager%2Finstallations") != std::string::npos);
		CHECK_EQ(api::download(job).path, "download");
		e.provider = Provider::Premiumize;
		e.source = Source::PmTransfers;
		e.group = true;
		inv.files.push_back({"pm23", "Extra/DLC.exfat", "DLC.exfat", "DLC.exfat", 100, ""});
		auto pm = plan_image_file(e, inv, 1);
		CHECK(pm.ok && pm.jobs.front().kind == "pmfile" && pm.jobs.front().url == "pm23");
		CHECK(!plan_install_all(e, inv).ok);
		CHECK_EQ(plan_download_all(e, inv).jobs.size(), size_t(2));
	}
	for (auto name : {"game.pkg", "game.fpkg", "part.ffpfsc.001", "game.zip", "pfs_image.dat", "image.iso"})
		CHECK(!is_disk_image(name));
}

TEST_MAIN()
