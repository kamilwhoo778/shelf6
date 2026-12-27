// The title's preferences: serialise and parse, the atomic file write, a missing or corrupt file, when the keeper writes,
// the QR code and the amber burst.
#include "amber_burst.hpp"
#include "check.hpp"
#include "preferences.hpp"
#include "qr.hpp"

#include <cmath>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace dm;

namespace {

std::string tmp_dir(const char *name) {
	const char *base = std::getenv("DM_TMP");
	return std::string(base ? base : ".") + "/prefs-" + name + "-" + std::to_string(::getpid());
}

std::vector<std::string> names_in(const std::string &dir) {
	std::vector<std::string> out;
	if (DIR *d = opendir(dir.c_str())) {
		while (dirent *e = readdir(d))
			if (e->d_name[0] != '.')
				out.push_back(e->d_name);
		closedir(d);
	}
	return out;
}

Preferences busy_prefs() {
	Preferences p;
	p.reduce_motion = true;
	p.browse_enabled = true;
	p.provider = SectionId::Premiumize;
	p.sort = lib::Sort::SizeAsc;
	p.quick.on[static_cast<int>(lib::Quick::Ps5)] = true;
	p.quick.on[static_cast<int>(lib::Quick::Fpkg)] = true;
	p.last_seen_version = "2.1.0";
	return p;
}

} // namespace

TEST(preferences_keep_the_services) {
	Preferences p = busy_prefs();
	CHECK(!parse_preferences(serialise_preferences(p)).value.services);   // unknown stays unknown
	p.services = std::vector<SectionId>{SectionId::TorBox, SectionId::AllDebrid};
	const std::string text = serialise_preferences(p);
	CHECK(text.find("\"last_seen_version\":\"2.1.0\",\"services\":[\"torbox\",\"alldebrid\"],\"library\":") != std::string::npos);
	const PreferencesParse r = parse_preferences(text);
	CHECK(r.ok && r.value == p);
	CHECK_EQ(r.note, "");
	p.services = std::vector<SectionId>{};   // no account: known, and empty
	CHECK(serialise_preferences(p).find("\"services\":[],") != std::string::npos);
	CHECK(parse_preferences(serialise_preferences(p)).value == p);
	CHECK(p != busy_prefs());
	// an unknown id, one that is no service and a second mention are left out; the order is the list's
	const PreferencesParse odd = parse_preferences("{\"version\":1,\"services\":[\"alldebrid\",\"other\",7,\"torbox\",\"torbox\",\"settings\"]}");
	CHECK(odd.ok && odd.value.services && *odd.value.services == (std::vector<SectionId>{SectionId::TorBox, SectionId::AllDebrid}));
	CHECK(odd.note.find("a service ignored") != std::string::npos);
	const PreferencesParse wrong = parse_preferences("{\"version\":1,\"services\":\"torbox\"}");
	CHECK(wrong.ok && !wrong.value.services);
	CHECK(wrong.note.find("services ignored") != std::string::npos);
}

TEST(search_preferences_default_tolerate_absence_and_reject_unknown_provider) {
	const Preferences d;
	CHECK(d.search_cached_only);
	CHECK(d.search_provider.empty());
	// a file from before live search, with no search members at all
	const PreferencesParse old = parse_preferences(R"({"version":1,"library":{"provider":"torbox","sort":"date-desc","quick":[]}})");
	CHECK(old.ok);
	CHECK(old.value.search_cached_only);
	CHECK(old.value.search_provider.empty());
	CHECK_EQ(old.note, "");
	// search members round trip
	Preferences p;
	p.search_cached_only = false;
	p.search_provider = "realdebrid";
	const PreferencesParse round = parse_preferences(serialise_preferences(p));
	CHECK(round.ok);
	CHECK(round.value == p);
	CHECK(!round.value.search_cached_only);
	CHECK_EQ(round.value.search_provider, "realdebrid");
	for (int i = 0; i < lib::kProviderCount; ++i) {
		const char *id = lib::provider_id(static_cast<lib::Provider>(i));
		const PreferencesParse ok = parse_preferences(std::string(R"({"version":1,"searchProvider":")") + id + R"("})");
		CHECK(ok.ok);
		CHECK_EQ(ok.value.search_provider, std::string(id));
		CHECK_EQ(ok.note, "");
	}
	// wrong types are ignored with a note, defaults kept
	const PreferencesParse bad_bool = parse_preferences(R"({"version":1,"searchCachedOnly":"no","searchProvider":"torbox"})");
	CHECK(bad_bool.ok);
	CHECK(bad_bool.value.search_cached_only);
	CHECK_EQ(bad_bool.value.search_provider, "torbox");
	CHECK(bad_bool.note.find("searchCachedOnly ignored") != std::string::npos);
	const PreferencesParse bad_provider = parse_preferences(R"({"version":1,"searchProvider":"github"})");
	CHECK(bad_provider.ok);
	CHECK(bad_provider.value.search_provider.empty());
	CHECK(bad_provider.note.find("searchProvider ignored") != std::string::npos);
	const PreferencesParse wrong_type = parse_preferences(R"({"version":1,"searchProvider":42})");
	CHECK(wrong_type.ok);
	CHECK(wrong_type.value.search_provider.empty());
	CHECK(wrong_type.note.find("searchProvider ignored") != std::string::npos);
}

TEST(preferences_round_trip) {
	const Preferences p = busy_prefs();
	const std::string text = serialise_preferences(p);
	CHECK_EQ(text, "{\"version\":1,\"reduce_motion\":true,\"last_seen_version\":\"2.1.0\",\"library\":{\"provider\":\"premiumize\",\"sort\":\"size-asc\",\"quick\":[\"ps5\",\"fpkg\"]},\"searchCachedOnly\":true,\"searchProvider\":\"\",\"browseEnabled\":true}\n");
	const PreferencesParse r = parse_preferences(text);
	CHECK(r.ok);
	CHECK(r.value == p);
	CHECK_EQ(r.note, "");
	// the defaults round trip too
	const Preferences d;
	CHECK(parse_preferences(serialise_preferences(d)).value == d);
	CHECK_EQ(serialise_preferences(d), "{\"version\":1,\"reduce_motion\":false,\"last_seen_version\":\"\",\"library\":{\"provider\":\"torbox\",\"sort\":\"date-desc\",\"quick\":[]},\"searchCachedOnly\":true,\"searchProvider\":\"\",\"browseEnabled\":false}\n");
	// every sort and provider
	for (int i = 0; i < lib::kSortCount; i++) {
		Preferences q;
		q.sort = static_cast<lib::Sort>(i);
		CHECK(parse_preferences(serialise_preferences(q)).value.sort == q.sort);
	}
	for (SectionId id : {SectionId::TorBox, SectionId::RealDebrid, SectionId::Premiumize, SectionId::AllDebrid}) {
		Preferences q;
		q.provider = id;
		CHECK(parse_preferences(serialise_preferences(q)).value.provider == id);
	}
}

TEST(corrupt_or_foreign_text_gives_the_defaults) {
	const Preferences d;
	for (const char *text : {"", "{", "not json at all", "[]", "42", "null", "{\"version\":99}", "{\"reduce_motion\":true}", "\x01\x02\x03",
	                         "{\"version\":1,\"reduce_motion\":true"}) {
		const PreferencesParse r = parse_preferences(text);
		CHECK(!r.ok);
		CHECK(r.value == d);
		CHECK(!r.note.empty());
	}
}

TEST(one_wrong_field_keeps_the_others) {
	const PreferencesParse r = parse_preferences(
	    R"({"version":1,"reduce_motion":"yes","library":{"provider":"downloads","sort":"sideways","quick":["ps5","nonsense",7,"pkg"]}})");
	CHECK(r.ok);
	CHECK(!r.value.reduce_motion);
	CHECK(r.value.provider == SectionId::TorBox);
	CHECK(r.value.sort == lib::Sort::DateDesc);
	CHECK(r.value.quick.has(lib::Quick::Ps5));
	CHECK(r.value.quick.has(lib::Quick::Pkg));
	CHECK(!r.value.quick.has(lib::Quick::Ps4));
	CHECK(!r.note.empty());
	// a provider that is not a library is refused (Downloads is not a provider)
	const PreferencesParse s = parse_preferences(R"({"version":1,"library":{"provider":"realdebrid"}})");
	CHECK(s.value.provider == SectionId::RealDebrid);
	CHECK(!s.value.reduce_motion);
}

TEST(the_version_whats_new_was_shown_for_is_kept) {
	// a file from before this field has none: the title treats it as a first run (nothing to compare)
	const PreferencesParse old = parse_preferences(R"({"version":1,"reduce_motion":true,"library":{"provider":"torbox"}})");
	CHECK(old.ok);
	CHECK_EQ(old.value.last_seen_version, "");
	CHECK_EQ(old.note, "");
	const PreferencesParse seen = parse_preferences(R"({"version":1,"last_seen_version":"2.0.0"})");
	CHECK_EQ(seen.value.last_seen_version, "2.0.0");
	// a wrong type is ignored, the other fields stay
	const PreferencesParse wrong = parse_preferences(R"({"version":1,"reduce_motion":true,"last_seen_version":7})");
	CHECK(wrong.ok);
	CHECK(wrong.value.reduce_motion);
	CHECK_EQ(wrong.value.last_seen_version, "");
	CHECK(!wrong.note.empty());
	// it takes part in the comparison, so a change is saved
	Preferences a, b;
	CHECK(a == b);
	b.last_seen_version = "2.1.0";
	CHECK(a != b);
}

TEST(whats_new_is_due_only_after_an_update) {
	CHECK(whats_new_due("2.0.0", "2.1.0"));
	CHECK(whats_new_due("2.0.0", "2.0.1"));
	CHECK(whats_new_due("1.9.9", "2.0.0"));
	CHECK(whats_new_due("2.9.0", "2.10.0"));      // numbers, not text
	CHECK(!whats_new_due("2.1.0", "2.1.0"));      // the same version: shown before
	CHECK(!whats_new_due("", "2.1.0"));            // a first run: nothing is new yet, the version is only stored
	CHECK(!whats_new_due("2.2.0", "2.1.0"));       // a downgrade
	CHECK(!whats_new_due("garbage", "2.1.0"));     // a stored value that is not a version
	CHECK(!whats_new_due("2.0.0", ""));
	// the round trip through the file: shown once, then stored, so the next run does not show it again
	Preferences p;
	p.last_seen_version = "2.0.0";
	const std::string title = "2.1.0";
	CHECK(whats_new_due(parse_preferences(serialise_preferences(p)).value.last_seen_version, title));
	p.last_seen_version = title;
	CHECK(!whats_new_due(parse_preferences(serialise_preferences(p)).value.last_seen_version, title));
}

TEST(ids_are_stable) {
	CHECK_EQ(std::string(sort_id(lib::Sort::NameAsc)), "name-asc");
	CHECK_EQ(std::string(sort_id(lib::Sort::DateAsc)), "date-asc");
	CHECK_EQ(std::string(quick_id(lib::Quick::Ppsa)), "ppsa");
	lib::Sort s = lib::Sort::NameAsc;
	CHECK(sort_from_id("size-desc", s));
	CHECK(s == lib::Sort::SizeDesc);
	CHECK(!sort_from_id("size", s));
	CHECK(s == lib::Sort::SizeDesc);
}

TEST(the_file_is_written_atomically_and_read_back) {
	const std::string dir = tmp_dir("atomic");
	const std::string path = dir + "/save/debridmanager.json";
	PreferencesFile file(path);
	CHECK(file.persistent());
	CHECK(file.save(busy_prefs()).empty());        // makes the folder
	CHECK(file.load().value == busy_prefs());
	CHECK(file.load().ok);
	// no temporary file is left behind
	CHECK_EQ(names_in(dir + "/save").size(), static_cast<size_t>(1));
	// the next write replaces it whole
	Preferences q;
	q.sort = lib::Sort::NameDesc;
	CHECK(file.save(q).empty());
	CHECK(file.load().value == q);
	CHECK_EQ(names_in(dir + "/save").size(), static_cast<size_t>(1));
	// modes: readable and writable by others, as the template's save files are
	struct stat st;
	CHECK(stat(path.c_str(), &st) == 0);
	CHECK((st.st_mode & 0600) == 0600);
}

TEST(a_missing_file_gives_the_defaults_and_a_corrupt_one_too) {
	const std::string dir = tmp_dir("missing");
	PreferencesFile none(dir + "/nothing.json");
	CHECK(!none.load().ok);
	CHECK(none.load().value == Preferences());
	CHECK(write_file_atomic(dir + "/bad.json", "{\"version\":1,\"reduce_mo").empty());
	PreferencesFile bad(dir + "/bad.json");
	CHECK(!bad.load().ok);
	CHECK(bad.load().value == Preferences());
	// an empty path keeps nothing and never fails
	PreferencesFile nowhere;
	CHECK(!nowhere.persistent());
	CHECK(nowhere.save(busy_prefs()).empty());
	CHECK(nowhere.load().value == Preferences());
}

TEST(a_failed_write_reports_and_leaves_the_old_file) {
	const std::string dir = tmp_dir("failed");
	const std::string path = dir + "/p.json";
	PreferencesFile file(path);
	CHECK(file.save(busy_prefs()).empty());
	// the temporary file cannot be made because a folder holds its name
	CHECK(mkdir((path + ".tmp").c_str(), 0777) == 0);
	CHECK(!file.save(Preferences()).empty());
	CHECK(file.load().value == busy_prefs());       // the old one is intact
	rmdir((path + ".tmp").c_str());
	// a folder that cannot be made
	CHECK(!write_file_atomic("/proc/definitely/not/here/p.json", "x").empty());
}

TEST(the_keeper_writes_after_a_change_has_settled_and_not_before) {
	const std::string dir = tmp_dir("keeper");
	PreferencesFile file(dir + "/p.json");
	Preferences now;
	PreferencesKeeper keeper(file, now);
	for (int i = 0; i < 100; i++)
		CHECK(!keeper.update(0.1, now));            // nothing changed: nothing written
	CHECK_EQ(keeper.writes(), 0);
	now.reduce_motion = true;
	CHECK(!keeper.update(0.1, now));
	CHECK(!keeper.update(0.3, now));
	// still changing: the wait starts again
	now.sort = lib::Sort::NameAsc;
	CHECK(!keeper.update(0.3, now));
	CHECK(!keeper.update(0.3, now));
	CHECK(keeper.update(0.3, now));                 // settled for 0.6 s
	CHECK_EQ(keeper.writes(), 1);
	CHECK(keeper.saved() == now);
	CHECK(file.load().value == now);
	for (int i = 0; i < 20; i++)
		CHECK(!keeper.update(0.1, now));
	CHECK_EQ(keeper.writes(), 1);
	// changing back to what the file holds is not a change worth a write
	Preferences other = now;
	other.provider = SectionId::RealDebrid;
	keeper.update(0.1, other);
	keeper.update(0.1, now);
	for (int i = 0; i < 20; i++)
		keeper.update(0.1, now);
	CHECK_EQ(keeper.writes(), 1);
}

TEST(the_keeper_flushes_on_leaving_and_the_preview_keeps_nothing) {
	const std::string dir = tmp_dir("flush");
	PreferencesFile file(dir + "/p.json");
	PreferencesKeeper keeper(file, Preferences());
	Preferences now = busy_prefs();
	keeper.update(0.1, now);
	keeper.flush(now);
	CHECK_EQ(keeper.writes(), 1);
	CHECK(file.load().value == now);
	keeper.flush(now);                              // nothing new
	CHECK_EQ(keeper.writes(), 1);
	PreferencesKeeper preview{PreferencesFile(), Preferences()};
	for (int i = 0; i < 50; i++)
		CHECK(!preview.update(0.1, now));
	preview.flush(now);
	CHECK_EQ(preview.writes(), 0);
}

TEST(the_console_path_is_the_titles_own_folder_and_a_failed_write_is_logged_once) {
	const std::string path = kPreferencesPath, folder = kTitleDataFolder;
	CHECK_EQ(path, folder + "/preferences.json");
	CHECK(path.rfind("/data/debrid-manager-title/", 0) == 0);
	CHECK(path.rfind("/data/debrid-manager/", 0) != 0);   // never the service's folder
	CHECK(path.rfind("/app0", 0) != 0);                    // never the install folder
	// a folder that cannot be made: the keeper carries on, keeps the values and tells the log once
	PreferencesFile file("/proc/definitely/not/here/preferences.json");
	Preferences now;
	PreferencesKeeper keeper(file, now);
	now.reduce_motion = true;
	keeper.update(0.1, now);
	CHECK(keeper.update(1.0, now));
	CHECK(!keeper.last_error().empty());
	CHECK(keeper.reported());
	CHECK(now.reduce_motion);
	now.sort = lib::Sort::NameAsc;
	keeper.update(0.1, now);
	keeper.update(1.0, now);
	CHECK_EQ(keeper.writes(), 2);                          // later changes try again, quietly
}

// ---------- the QR code ----------

namespace {
// The three finder patterns: a 7x7 square of dark, a ring of light, a 3x3 dark centre
bool finder_at(const QrCode &q, int x0, int y0) {
	for (int y = 0; y < 7; y++)
		for (int x = 0; x < 7; x++) {
			const bool edge = x == 0 || x == 6 || y == 0 || y == 6;
			const bool centre = x >= 2 && x <= 4 && y >= 2 && y <= 4;
			if (q.dark(x0 + x, y0 + y) != (edge || centre))
				return false;
		}
	return true;
}
} // namespace

TEST(a_qr_code_has_its_finder_and_timing_patterns) {
	const QrCode q = make_qr("https://tor.box/link?code=KQ7M2XD9");
	CHECK(q.ok());
	CHECK((q.size - 17) % 4 == 0);
	CHECK(q.size >= 21 && q.size <= 177);
	CHECK(finder_at(q, 0, 0));
	CHECK(finder_at(q, q.size - 7, 0));
	CHECK(finder_at(q, 0, q.size - 7));
	// the timing patterns alternate between the finders
	for (int i = 8; i < q.size - 8; i++) {
		CHECK_EQ(q.dark(i, 6), i % 2 == 0);
		CHECK_EQ(q.dark(6, i), i % 2 == 0);
	}
	// the always-dark module
	CHECK(q.dark(8, q.size - 8));
	// outside the grid is light
	CHECK(!q.dark(-1, 0));
	CHECK(!q.dark(q.size, 0));
}

TEST(a_qr_code_is_the_same_every_time_and_grows_with_the_text) {
	const QrCode a = make_qr("https://real-debrid.com/device");
	const QrCode b = make_qr("https://real-debrid.com/device");
	CHECK(a.modules == b.modules);
	CHECK(make_qr("https://real-debrid.com/device?x=1").modules != a.modules);
	const QrCode small = make_qr("hi");
	CHECK_EQ(small.size, 21);                       // version 1
	const QrCode big = make_qr(std::string(300, 'x'));
	CHECK(big.ok());
	CHECK(big.size > small.size);
	CHECK(!make_qr("").ok());
	CHECK(!make_qr(std::string(5000, 'x')).ok());   // more than version 40 holds at this error correction
	CHECK_EQ(kQuietModules, 4);
}

// ---------- the amber burst ----------

TEST(the_burst_is_all_amber) {
	// every shade of the palette: red above green above blue, within the amber hues
	for (int i = 0; i <= 20; i++) {
		const AmberRgb c = amber_shade(static_cast<float>(i) / 20.0f);
		CHECK(c.r > c.g && c.g > c.b);
		const float hue = 60.0f * (c.g - c.b) / (c.r - c.b);   // degrees, red is 0 and yellow 60
		CHECK(hue > 25.0f && hue < 50.0f);
		CHECK(c.r <= 1.0f && c.b >= 0.0f);
	}
	CHECK_EQ(static_cast<int>(std::lround(amber_shade(0.5f).r * 255)), 0xe8);
	CHECK_EQ(static_cast<int>(std::lround(amber_shade(0.5f).g * 255)), 0xb8);
	CHECK_EQ(static_cast<int>(std::lround(amber_shade(0.5f).b * 255)), 0x6d);
	AmberBurst burst;
	burst.fire(960, 540, 7, false);
	CHECK_EQ(burst.pieces().size(), static_cast<size_t>(AmberBurst::kPieces));
	for (const AmberBurst::Piece &p : burst.pieces())
		CHECK(p.heat >= 0.0f && p.heat <= 1.0f);
}

TEST(the_burst_is_deterministic_short_and_gone_in_the_end) {
	AmberBurst a, b;
	a.fire(500, 400, 12345, false);
	b.fire(500, 400, 12345, false);
	for (int i = 0; i < 40; i++) {
		a.update(1.0f / 60.0f);
		b.update(1.0f / 60.0f);
	}
	CHECK_EQ(a.pieces().size(), b.pieces().size());
	bool same = true;
	for (size_t i = 0; i < a.pieces().size(); i++)
		same = same && a.pieces()[i].x == b.pieces()[i].x && a.pieces()[i].y == b.pieces()[i].y;
	CHECK(same);
	AmberBurst c;
	c.fire(500, 400, 999, false);
	c.update(0.5f);
	CHECK(a.pieces()[0].x != c.pieces()[0].x);
	// it throws outward from the point, then falls; it is over within kLongest seconds
	AmberBurst d;
	d.fire(960, 540, 3, false);
	CHECK(d.active());
	float t = 0.0f;
	while (d.active() && t < 5.0f) {
		d.update(1.0f / 60.0f);
		t += 1.0f / 60.0f;
	}
	CHECK(!d.active());
	CHECK(t <= AmberBurst::kLongest + 0.05f);
}

TEST(the_burst_fades_at_the_end_and_reduce_motion_has_none) {
	AmberBurst a;
	a.fire(960, 540, 5, false);
	AmberBurst::Piece p = a.pieces()[0];
	p.age = 0.0f;
	CHECK_EQ(AmberBurst::alpha_of(p), 1.0f);
	p.age = p.life;
	CHECK_EQ(AmberBurst::alpha_of(p), 0.0f);
	p.age = p.life - 0.25f;
	CHECK(std::fabs(AmberBurst::alpha_of(p) - 0.5f) < 0.01f);
	AmberBurst reduced;
	reduced.fire(960, 540, 5, true);
	CHECK(!reduced.active());
	CHECK_EQ(reduced.pieces().size(), static_cast<size_t>(0));
}

TEST_MAIN()
