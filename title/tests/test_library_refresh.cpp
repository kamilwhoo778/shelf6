// The libraries refresh themselves: when a loaded library is looked at again (a minute after it was selected, every two minutes on
// screen, when the service comes back), what a light refresh merges (new on top, changed rows updated, the rest kept), when a whole
// reload in the background replaces the list (every 15 minutes, and for a list that is not newest first), and what stays quiet (a
// failure, the first load, a library nobody is looking at). Time is the scripted source's ticked time: minutes pass in a moment.
#include "check.hpp"
#include "fixture_service.hpp"
#include "grid_nav.hpp"
#include "library_hub.hpp"
#include "logcapture.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace dm;
using namespace dm::lib;

namespace {

std::string fixture_dir() {
	const char *dir = std::getenv("DM_FIXTURES");
	return dir ? dir : ".";
}

std::string fixture(const std::string &name) {
	std::ifstream file(fixture_dir() + "/" + name, std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

Snapshot snapshot_with(const std::string &status_file, bool connected = true) {
	Snapshot s;
	s.seq = 1;
	s.at_ms = 1000;
	s.daemon.state = connected ? DaemonState::Connected : DaemonState::Failed;
	json::ParseResult r = json::parse(fixture(status_file));
	s.status.value = r.value;
	s.status.at_ms = 1000;
	return s;
}

int number_in(const std::string &path, const std::string &name) {
	const size_t at = path.find(name + "=");
	return at == std::string::npos ? 0 : std::atoi(path.c_str() + at + name.size() + 1);
}

// "2026-06-DDTHH:MM:00Z" for a minute (a larger one is later), so entries have dates and the library can tell its order
std::string iso(int minute) {
	char buf[40];
	std::snprintf(buf, sizeof buf, "2026-06-%02dT%02d:%02d:00Z", 1 + minute / 1440, (minute / 60) % 24, minute % 60);
	return buf;
}

// A TorBox account's torrents, newest first as the provider lists them: what the test changes in the "cloud" is what the next page request sees
struct Cloud {
	struct Item {
		int id;
		std::string name;
		bool ready = true;
		int64_t size = 1000;
	};
	std::vector<Item> items;   // newest first
	int top = 0;               // the newest id
	bool oldest_first = false; // a provider that does not list newest first

	explicit Cloud(int count, int first_id = 1000) {
		for (int i = count - 1; i >= 0; i--)
			items.push_back({first_id + i, "Item " + std::to_string(first_id + i)});
		top = first_id + count - 1;
	}
	Item &add(const std::string &name, bool ready = true) {
		items.insert(items.begin(), {++top, name, ready, 1000});
		return items.front();
	}
	void add_many(int n) {
		for (int i = 0; i < n; i++)
			add("Fresh " + std::to_string(top + 1));
	}
	Item *find(int id) {
		for (Item &i : items)
			if (i.id == id)
				return &i;
		return nullptr;
	}
	void remove(int id) {
		for (size_t i = 0; i < items.size(); i++)
			if (items[i].id == id) {
				items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
				return;
			}
	}
	std::string page(const Request &r) const {
		const int offset = number_in(r.path, "offset"), limit = number_in(r.path, "limit");
		std::vector<const Item *> order;
		for (const Item &i : items)
			order.push_back(&i);
		if (oldest_first)
			std::reverse(order.begin(), order.end());
		std::string out = "{\"success\":true,\"data\":[";
		bool first = true;
		for (int i = offset; i < static_cast<int>(order.size()) && i < offset + limit; i++) {
			const Item &it = *order[static_cast<size_t>(i)];
			if (!first)
				out += ",";
			first = false;
			out += "{\"id\":" + std::to_string(it.id) + ",\"name\":\"" + it.name + "\",\"size\":" + std::to_string(it.size) + ",\"created_at\":\"" +
			       iso(it.id - 1000) + "\",";
			if (it.ready)
				out += "\"download_present\":true,\"download_state\":\"cached\",\"files\":[{\"id\":1,\"name\":\"f.pkg\",\"size\":" + std::to_string(it.size) + "}]}";
			else
				out += "\"download_present\":false,\"download_state\":\"downloading\",\"progress\":0.4,\"files\":[]}";
		}
		return out + "]}";
	}
};

std::string empty_torbox() { return "{\"success\":true,\"data\":[]}"; }

constexpr double kFrame = 0.5;   // seconds of ticked time a frame is

// A signed-in account with `count` torrents in the cloud, and the screens' side of the hub: a frame ticks the source, delivers the
// answers, and does what the library section does every frame (update, ensure, keep_fresh)
struct Rig {
	std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(fixture_dir());
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(snapshot_with("status-signed-in.json"));
	ResultRouter router{*source};
	ToastQueue toasts;
	LibraryHub hub{router, toasts};
	Snapshot snap = snapshot_with("status-signed-in.json");
	Cloud cloud;
	Cloud web{0, 2000};   // the account's web downloads: none, until a test adds some
	LibraryHub::Screen screen;
	Provider watching = Provider::TorBox;

	explicit Rig(int count = 12) : cloud(count) {
		service->generate("list?kind=webdl", [this](const Request &r) { return web.page(r); });
		service->generate("list?kind=usenet", [](const Request &) { return empty_torbox(); });
		service->generate("list?kind=torrents", [this](const Request &r) { return cloud.page(r); });
		auto svc = service;
		source->respond([svc](const Request &r) { return (*svc)(r); });
		hub.update(snap);
		screen.on[0] = true;   // TorBox is on screen
	}
	void frame() {
		source->tick(kFrame);
		router.pump();
		hub.update(snap);
		hub.ensure(watching);
		hub.keep_fresh(screen);
		screen.entered = false;
	}
	void pass(double seconds) {
		for (double t = 0.0; t < seconds - 1e-9; t += kFrame)
			frame();
	}
	// the first load, with everything on screen; the clock is a few seconds in when it ends
	void load() {
		pass(5);
		CHECK(!hub.listing(Provider::TorBox, false, "", Sort::DateDesc).loading);
	}
	const LibraryHub::Listing &all() { return hub.listing(Provider::TorBox, false, "", Sort::DateDesc); }
	size_t count(const std::string &prefix) const {
		size_t n = 0;
		for (const Request &r : service->requests)
			if (r.path.compare(0, prefix.size(), prefix) == 0)
				n++;
		return n;
	}
	size_t log_lines(LogCapture &log, const std::string &part) const {
		size_t n = 0;
		for (const std::string &line : log.all())
			if (line.find(part) != std::string::npos)
				n++;
		return n;
	}
	size_t exact(const std::string &path) const {
		size_t n = 0;
		for (const Request &r : service->requests)
			if (r.path == path)
				n++;
		return n;
	}
	// requests of a light refresh or a whole reload: the first page of a source with the service's cache bypassed
	size_t fresh(const char *kind = "torrents", int offset = 0) const {
		return count(std::string("list?kind=") + kind + "&limit=250&offset=" + std::to_string(offset) + "&fresh=1");
	}
	bool has_toast(const std::string &part) const {
		for (const Toast &t : toasts.items())
			if (t.text.find(part) != std::string::npos)
				return true;
		return false;
	}
	void sign_out(Provider p) {
		std::string text = snap.status.value.dump();
		const std::string key = std::string("\"") + provider_id(p) + "\":{";
		const size_t at = text.find(key);
		const size_t flag = text.find("\"logged_in\":true", at);
		text.replace(flag, 16, "\"logged_in\":false");
		snap.status.value = json::parse(text).value;
		hub.update(snap);
	}
};

bool has_name(const LibraryHub::Listing &l, const std::string &name) {
	for (const Entry *e : l.rows)
		if (e->name == name)
			return true;
	return false;
}

} // namespace

// ---------- when ----------

TEST(a_loaded_library_is_looked_at_again_every_two_minutes_while_it_is_on_screen) {
	Rig rig;
	rig.load();
	CHECK_EQ(rig.fresh(), size_t(0));
	rig.pass(100);          // 105 s in: not yet
	CHECK_EQ(rig.fresh(), size_t(0));
	rig.pass(30);           // 135 s: the first tick has come
	CHECK_EQ(rig.fresh(), size_t(1));
	CHECK_EQ(rig.fresh("webdl"), size_t(1));
	CHECK_EQ(rig.fresh("usenet"), size_t(1));
	rig.pass(100);          // 235 s: not again yet
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.pass(30);           // 265 s: the second
	CHECK_EQ(rig.fresh(), size_t(2));
}

TEST(selecting_a_provider_refreshes_a_list_older_than_a_minute_and_leaves_a_younger_one_alone) {
	Rig rig;
	rig.screen.on[0] = false;   // not on screen while it loads: the load is the hub's own business
	rig.load();
	rig.pass(40);
	rig.screen.on[0] = true;    // selected on the rail, 45 s after it loaded: younger than a minute
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(0));
	rig.hub.left();
	rig.screen.on[0] = false;
	rig.pass(30);               // 75 s old
	rig.screen.on[0] = true;
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(1));   // selected again: asked at once
	rig.pass(5);
	// entering its content counts the same: 100 s after that refresh, focused again
	rig.pass(60);
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.screen.entered = true;
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(2));
	rig.pass(5);
	rig.screen.entered = true;  // moments after a refresh: nothing
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(2));
}

TEST(nothing_is_asked_when_the_library_is_not_on_screen_not_signed_in_or_not_loaded) {
	{
		Rig rig;
		rig.screen.on[0] = false;
		rig.load();
		rig.pass(600);
		CHECK_EQ(rig.fresh(), size_t(0));   // ten minutes, nobody looking
	}
	{
		Rig rig;   // the first load is still running: its first page is never answered
		rig.service->hold("list?kind=torrents");
		rig.pass(600);
		CHECK_EQ(rig.count("list?kind=torrents"), size_t(1));   // just the page of the load
		CHECK_EQ(rig.fresh(), size_t(0));
		CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string());   // nothing to say about a library that has not loaded
	}
	{
		Rig rig;
		rig.load();
		rig.sign_out(Provider::TorBox);
		rig.pass(600);
		CHECK_EQ(rig.fresh(), size_t(0));
	}
	{
		Rig rig;   // the service is gone: nothing to ask
		rig.load();
		rig.snap = snapshot_with("status-signed-in.json", false);
		rig.pass(600);
		CHECK_EQ(rig.fresh(), size_t(0));
	}
}

TEST(coming_back_to_the_front_or_the_service_answering_again_refreshes_what_is_on_screen_when_it_is_old) {
	Rig rig;
	rig.load();
	rig.pass(30);
	rig.hub.came_back();   // 35 s old: left alone
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(0));
	rig.pass(40);          // 75 s old, the tick (120 s) is far off
	rig.hub.came_back();
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.pass(70);          // 75 s after that: the service goes away and comes back
	rig.snap = snapshot_with("status-signed-in.json", false);
	rig.pass(2);
	rig.snap = snapshot_with("status-signed-in.json", true);
	rig.pass(2);
	CHECK_EQ(rig.fresh(), size_t(2));
	// a first connection is not a coming back
	Rig fresh_rig;
	fresh_rig.load();
	CHECK_EQ(fresh_rig.fresh(), size_t(0));
}

TEST(one_refresh_at_a_time_per_provider_and_never_during_a_load) {
	Rig rig;
	rig.load();
	rig.service->slow("list?kind=torrents&limit=250&offset=0&fresh=1", 30.0);
	rig.pass(125);   // the tick fires, and its answer takes 30 s
	CHECK_EQ(rig.fresh(), size_t(1));
	// everything that could ask again, while it is out
	for (int i = 0; i < 10; i++) {
		rig.hub.came_back();
		rig.screen.entered = true;
		rig.hub.left();
		rig.frame();
	}
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.pass(40);    // answered
	CHECK_EQ(rig.fresh(), size_t(1));
	// a load of the provider (the user's Refresh library) is not interrupted by a tick either
	rig.service->forget("list?kind=torrents&limit=250&offset=0&fresh=1");
	rig.service->slow("list?kind=torrents&limit=250&offset=0&fresh=1", 300.0);
	rig.hub.refresh(Provider::TorBox);   // its first page is a fresh page too, and slow
	const size_t before = rig.fresh();
	rig.pass(300);
	CHECK_EQ(rig.fresh(), before);   // the load runs: the ticks wait for it
}

// ---------- the light refresh ----------

TEST(new_entries_lead_changed_ones_update_and_the_rest_stays) {
	Rig rig(12);
	rig.cloud.find(1008)->ready = false;   // still downloading: not in the library yet
	rig.load();
	CHECK_EQ(rig.all().rows.size(), size_t(11));
	const uint64_t revision = rig.all().revision;
	CHECK(!rig.has_toast("new in"));   // nothing is said about the first load

	// a refresh that finds nothing new changes nothing: no revision, no toast
	rig.pass(125);
	CHECK_EQ(rig.fresh(), size_t(1));
	CHECK_EQ(rig.all().revision, revision);
	CHECK(rig.toasts.empty());

	// two new downloads, one that finished, one that changed size
	rig.cloud.add("Brand new A");
	rig.cloud.add("Brand new B");
	rig.cloud.find(1008)->ready = true;
	rig.cloud.find(1002)->size = 2000;
	const Entry *kept_before = rig.hub.find("torbox:torrents:1005");
	CHECK(kept_before != nullptr);
	const std::string kept_name = kept_before->name;
	rig.pass(125);
	CHECK_EQ(rig.fresh(), size_t(2));
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(l.rows.size(), size_t(14));
	CHECK(l.revision != revision);
	CHECK_EQ(l.rows[0]->name, std::string("Brand new B"));   // newest first: the new ones are on top
	CHECK_EQ(l.rows[1]->name, std::string("Brand new A"));
	CHECK(has_name(l, "Item 1008"));                          // the one that finished is listed now
	const Entry *size_changed = rig.hub.find("torbox:torrents:1002");
	CHECK(size_changed != nullptr && size_changed->size == 2000);
	const Entry *kept = rig.hub.find("torbox:torrents:1005");
	CHECK(kept != nullptr && kept->name == kept_name);
	CHECK(rig.has_toast("3 new in TorBox"));                   // two new and one that became ready
	// no loading state, no failure, nothing partial: the screen saw none of it
	CHECK(!l.loading && !l.partial && !l.fetching && l.failures.empty());
}

TEST(the_note_counts_what_the_library_lists_and_says_one_in_the_singular) {
	Rig rig(5);
	rig.load();
	rig.cloud.add("One more");
	rig.pass(125);
	CHECK(rig.has_toast("1 new in TorBox"));
	CHECK(!rig.has_toast("1 new in TorBox entries"));
	// a download that is still running is not in the library yet: nothing to announce
	rig.toasts.dismiss_all();
	rig.toasts.update(5.0f);
	rig.cloud.add("Still downloading", false);
	rig.pass(120);
	CHECK(!rig.has_toast("new in"));
	CHECK(!has_name(rig.all(), "Still downloading"));
	// when it is done it is new to the library
	rig.cloud.items.front().ready = true;
	rig.pass(120);
	CHECK(rig.has_toast("1 new in TorBox"));
	CHECK(has_name(rig.all(), "Still downloading"));
}

TEST(the_focused_entry_stays_focused_when_entries_come_in_above_it) {
	Rig rig(12);
	rig.load();
	const GridMetrics grid{2, 148.0f, 20.0f};
	LibraryHub::Listing l = rig.all();
	const int cell = 4;
	const std::string key = l.rows[cell]->key;
	rig.cloud.add_many(3);
	rig.pass(125);
	const LibraryHub::Listing &after = rig.all();
	CHECK_EQ(after.rows.size(), size_t(15));
	const Followed f = follow_card(static_cast<int>(after.rows.size()), cell, key, [&](int i) -> const std::string & { return after.rows[static_cast<size_t>(i)]->key; }, grid);
	CHECK(f.found);
	CHECK_EQ(f.cell, 7);   // the same entry, three places later
	CHECK_EQ(after.rows[static_cast<size_t>(f.cell)]->key, key);
	CHECK_EQ(f.shift, 168.0f);   // from row 2 to row 3: a scrolled grid moves one row with it
	// the details panel finds its entry by key just the same
	const Entry *entry = rig.hub.find(key);
	CHECK(entry != nullptr && entry->key == key);
}

TEST(page_two_is_asked_only_when_the_whole_first_page_was_new) {
	Rig rig(300);   // two pages: 250 and 50
	rig.load();
	CHECK_EQ(rig.all().rows.size(), size_t(300));
	rig.cloud.add_many(3);
	rig.pass(125);
	CHECK_EQ(rig.fresh("torrents", 0), size_t(1));
	CHECK_EQ(rig.fresh("torrents", 250), size_t(0));   // three new of 250 rows: that is all there was
	CHECK_EQ(rig.all().rows.size(), size_t(303));

	// 300 new: the whole first page is new, so the second is looked at; it holds the end of them and what was known
	rig.cloud.add_many(300);
	rig.pass(120);
	CHECK_EQ(rig.fresh("torrents", 0), size_t(2));
	CHECK_EQ(rig.fresh("torrents", 250), size_t(1));
	CHECK_EQ(rig.fresh("torrents", 500), size_t(0));   // never a third
	CHECK_EQ(rig.all().rows.size(), size_t(603));
	CHECK(rig.has_toast("300 new in TorBox"));
}

TEST(a_first_and_a_second_page_that_were_all_new_end_in_a_whole_reload) {
	Rig rig(100);
	rig.load();
	rig.cloud.add_many(600);   // the first two pages hold nothing that was known
	rig.pass(125);
	CHECK_EQ(rig.fresh("torrents", 250), size_t(2));   // the second page of the light refresh, and of the whole reload
	CHECK_EQ(rig.fresh("torrents", 500), size_t(1));   // the whole reload went on to the third
	CHECK_EQ(rig.all().rows.size(), size_t(700));
	CHECK(rig.has_toast("600 new in TorBox"));          // counted once: the whole reload does not count what the light refresh brought
}

TEST(a_failed_light_refresh_is_silent_logged_once_in_a_while_and_tried_again_at_the_next_tick) {
	LogCapture log;
	Rig rig;
	rig.load();
	rig.service->fail("list?kind=torrents&limit=250&offset=0&fresh=1", "TorBox is busy");
	rig.pass(125);
	CHECK_EQ(rig.fresh(), size_t(1));
	const LibraryHub::Listing &l = rig.all();
	CHECK(l.failures.empty() && !l.partial && !l.loading);   // nothing on screen
	CHECK(rig.toasts.empty());
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string("Updated 2 min ago"));   // it did not get any younger
	size_t lines = 0;
	for (const std::string &line : log.all())
		if (line.find("refresh failed") != std::string::npos)
			lines++;
	CHECK_EQ(lines, size_t(1));
	rig.pass(120);   // the next tick asks again; the log keeps quiet
	CHECK_EQ(rig.fresh(), size_t(2));
	rig.pass(120);
	CHECK_EQ(rig.fresh(), size_t(3));
	lines = 0;
	for (const std::string &line : log.all())
		if (line.find("refresh failed") != std::string::npos)
			lines++;
	CHECK_EQ(lines, size_t(1));
	rig.pass(480);   // ten minutes after the first line
	lines = 0;
	for (const std::string &line : log.all())
		if (line.find("refresh failed") != std::string::npos)
			lines++;
	CHECK_EQ(lines, size_t(2));
	// the failure is over: the next tick works and the library is as young as the answer
	rig.service->forget("list?kind=torrents&limit=250&offset=0&fresh=1");
	rig.cloud.add("Back again");
	rig.pass(125);
	CHECK(has_name(rig.all(), "Back again"));
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string("Updated just now"));
}

TEST(a_refresh_that_the_user_starts_replaces_one_in_flight_and_still_reloads_everything) {
	Rig rig(30);
	rig.load();
	rig.service->slow("list?kind=torrents&limit=250&offset=0&fresh=1", 20.0);
	rig.cloud.add("Seen by the user's refresh");
	rig.pass(125);   // a light refresh is out
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.hub.refresh(Provider::TorBox);   // Options > Refresh library
	rig.pass(60);
	CHECK_EQ(rig.all().rows.size(), size_t(31));
	CHECK(!rig.all().loading && !rig.all().partial);
	// the answer of the light refresh was dropped, so it said nothing; the user's refresh says nothing of its own either
	CHECK(!rig.has_toast("new in"));
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string("Updated just now"));
}

// ---------- the whole reload in the background ----------

TEST(the_whole_list_is_read_again_in_the_background_every_fifteen_minutes_and_a_deletion_shows) {
	Rig rig(12);
	rig.load();
	rig.cloud.remove(1005);
	CHECK(has_name(rig.all(), "Item 1005"));
	rig.pass(955);   // seven light refreshes: they bring what is new, they cannot see what is gone
	CHECK(has_name(rig.all(), "Item 1005"));
	CHECK_EQ(rig.fresh(), size_t(7));
	const size_t rows = rig.all().rows.size();
	// the reload that is due now takes a while: the screen holds what it had, with no loading state
	rig.service->slow("list?kind=torrents&limit=250&offset=0&fresh=1", 20.0);
	for (int i = 0; i < 20; i++) {
		rig.pass(1);
		const LibraryHub::Listing &l = rig.all();
		CHECK(!l.loading && !l.fetching && !l.partial && l.failures.empty());
		if (rig.fresh() == 8 && i < 10)
			CHECK_EQ(l.rows.size(), rows);   // still the old list while the new one is on its way
	}
	CHECK_EQ(rig.fresh(), size_t(8));
	rig.pass(30);
	CHECK(!has_name(rig.all(), "Item 1005"));
	CHECK_EQ(rig.all().rows.size(), rows - 1);
	CHECK(rig.toasts.empty());   // nothing came in
}

TEST(a_whole_reload_pages_with_the_cache_bypassed_and_replaces_the_list_only_when_it_is_complete) {
	Rig rig(300);   // two pages
	rig.load();
	rig.cloud.remove(1100);
	rig.pass(955);
	CHECK_EQ(rig.fresh("torrents", 250), size_t(0));   // light refreshes: page one only
	rig.service->slow("list?kind=torrents&limit=250&offset=250&fresh=1", 15.0);
	const size_t rows = rig.all().rows.size();
	rig.pass(10);   // the reload is due: its first page is in, its second is slow
	CHECK_EQ(rig.fresh("torrents", 250), size_t(1));   // every page of the reload bypasses the service's cache
	CHECK_EQ(rig.all().rows.size(), rows);              // not a half list
	CHECK(!rig.all().loading && !rig.all().partial);
	rig.pass(20);
	CHECK_EQ(rig.all().rows.size(), rows - 1);
	CHECK(!has_name(rig.all(), "Item 1100"));
}

TEST(a_first_page_that_fails_on_the_tick_of_a_whole_reload_keeps_the_list_and_the_next_tick_reads_it_whole) {
	LogCapture log;
	Rig rig(12);
	rig.load();
	rig.cloud.remove(1005);
	rig.pass(955);
	rig.service->fail("list?kind=torrents&limit=250&offset=0&fresh=1", "TorBox is busy");
	rig.pass(130);   // the first page fails, so no reload begins
	CHECK(has_name(rig.all(), "Item 1005"));
	CHECK(rig.all().failures.empty() && !rig.all().partial);
	rig.service->forget("list?kind=torrents&limit=250&offset=0&fresh=1");
	rig.pass(130);   // the next tick: the whole list is still due, and works
	CHECK(!has_name(rig.all(), "Item 1005"));
}

TEST(a_list_that_is_not_newest_first_is_read_whole_in_the_background_at_every_tick) {
	Rig rig(12);
	rig.cloud.oldest_first = true;   // the provider lists the oldest first: a first page says nothing about what is new
	rig.load();
	CHECK_EQ(rig.all().rows.size(), size_t(12));
	rig.cloud.remove(1005);
	rig.cloud.add("Newest of all");
	rig.pass(125);   // one tick: a deletion shows already, which a first page could not say
	CHECK(!has_name(rig.all(), "Item 1005"));
	CHECK(has_name(rig.all(), "Newest of all"));
	CHECK(rig.has_toast("1 new in TorBox"));
}

TEST(premiumize_is_one_list_so_it_is_read_whole_and_what_was_learnt_about_its_groups_stays) {
	Rig rig;
	rig.service->file("pm/folder", "pm-root.json");   // the cloud as it was
	rig.hub.ensure(Provider::Premiumize);
	rig.screen.on[0] = false;
	rig.screen.on[2] = true;
	rig.watching = Provider::Premiumize;
	rig.pass(60);
	const LibraryHub::Listing &l0 = rig.hub.listing(Provider::Premiumize, false, "", Sort::NameAsc);
	CHECK_EQ(l0.rows.size(), size_t(6));
	CHECK_EQ(l0.files_pending, 0);
	const size_t group_reads = rig.count("pm/folder?id=");
	const uint64_t revision = l0.revision;
	rig.pass(125);   // a tick: both lists asked again, nothing changed, so nothing is touched and no group is read again
	CHECK_EQ(rig.count("pm/folder"), size_t(1) + group_reads + 1);
	CHECK_EQ(rig.count("pm/transfers"), size_t(2));
	CHECK_EQ(rig.hub.listing(Provider::Premiumize, false, "", Sort::NameAsc).revision, revision);
	// a new folder in the cloud: it shows, its files are read, and the group that was read before keeps its size
	rig.service->forget("pm/folder");
	rig.service->file("pm/folder", "pm-root-fresh.json");
	rig.pass(125);
	const LibraryHub::Listing &l1 = rig.hub.listing(Provider::Premiumize, false, "", Sort::NameAsc);
	CHECK_EQ(l1.rows.size(), size_t(7));
	CHECK(rig.has_toast("1 new in Premiumize"));
	CHECK_EQ(l1.files_pending, 0);
	const Entry *aurora = rig.hub.find("premiumize:pm-cloud:fAurora");
	const Entry *fresh = rig.hub.find("premiumize:pm-cloud:fFresh");
	CHECK(aurora != nullptr && aurora->has_files && aurora->files.size() == 4);
	CHECK(aurora != nullptr && aurora->size == int64_t(15) * 1073741824 + int64_t(2) * 1073741824 + 800 * 1048576 + 650 * 1048576);
	CHECK(fresh != nullptr && fresh->has_files && fresh->size == int64_t(2) * 1073741824);
	CHECK_EQ(rig.exact("pm/folder?id=fAurora"), size_t(1));   // not read again
}

TEST(real_debrid_asks_its_first_page_and_updates_in_place) {
	Rig rig;
	std::vector<std::string> ids = {"R5", "R4", "R3", "R2", "R1"};   // newest first
	std::string status = "downloaded";
	auto page = [&](const Request &r) {
		const int limit = number_in(r.path, "limit"), pg = number_in(r.path, "page");
		std::string out = "{\"ok\":true,\"total\":" + std::to_string(ids.size()) + ",\"data\":[";
		bool first = true;
		for (int i = (pg - 1) * limit; i < static_cast<int>(ids.size()) && i < pg * limit; i++) {
			if (!first)
				out += ",";
			first = false;
			const std::string &id = ids[static_cast<size_t>(i)];
			out += "{\"id\":\"" + id + "\",\"filename\":\"rd " + id + "\",\"status\":\"" + (id == "R2" ? status : std::string("downloaded")) +
			       "\",\"added\":\"2026-06-01T10:0" + id.substr(1) + ":00.000Z\",\"links\":[\"l\"]}";
		}
		return out + "]}";
	};
	rig.service->generate("rd/torrents", page);
	rig.service->generate("rd/downloads", [](const Request &) { return std::string("{\"ok\":true,\"total\":0,\"data\":[]}"); });
	status = "downloading";
	rig.screen.on[0] = false;
	rig.screen.on[1] = true;
	rig.watching = Provider::RealDebrid;
	rig.pass(10);
	const LibraryHub::Listing &l0 = rig.hub.listing(Provider::RealDebrid, false, "", Sort::DateDesc);
	CHECK_EQ(l0.rows.size(), size_t(4));   // the one that is downloading is not listed
	ids.insert(ids.begin(), "R6");
	status = "downloaded";
	rig.pass(125);
	CHECK_EQ(rig.count("rd/torrents?limit=1000&page=1"), size_t(2));
	CHECK_EQ(rig.count("rd/torrents?limit=1000&page=2"), size_t(0));
	const LibraryHub::Listing &l1 = rig.hub.listing(Provider::RealDebrid, false, "", Sort::DateDesc);
	CHECK_EQ(l1.rows.size(), size_t(6));
	CHECK_EQ(l1.rows[0]->id, std::string("R6"));
	CHECK(rig.has_toast("2 new in Real-Debrid"));   // R6, and R2 that finished
}

TEST(an_all_providers_view_refreshes_every_signed_in_provider_the_same_way) {
	Rig rig;
	rig.hub.ensure(Provider::TorBox);
	rig.hub.ensure(Provider::RealDebrid);
	rig.hub.ensure(Provider::Premiumize);
	rig.screen.on = {true, true, true};
	rig.pass(60);
	CHECK_EQ(rig.count("pm/transfers"), size_t(1));
	rig.pass(125);
	CHECK_EQ(rig.count("pm/transfers"), size_t(2));
	CHECK_EQ(rig.count("rd/torrents?limit=1000&page=1"), size_t(2));
	CHECK_EQ(rig.fresh(), size_t(1));
}

TEST(the_updated_text_says_how_old_the_library_is) {
	CHECK_EQ(updated_text(-1), std::string());
	CHECK_EQ(updated_text(0), std::string("Updated just now"));
	CHECK_EQ(updated_text(59999), std::string("Updated just now"));
	CHECK_EQ(updated_text(60000), std::string("Updated 1 min ago"));
	CHECK_EQ(updated_text(3 * 60000 + 59000), std::string("Updated 3 min ago"));
	CHECK_EQ(updated_text(59 * 60000 + 59000), std::string("Updated 59 min ago"));
	CHECK_EQ(updated_text(60 * 60000), std::string("Updated 1 hour ago"));
	CHECK_EQ(updated_text(150 * 60000), std::string("Updated 2 hours ago"));

	Rig rig;
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string());   // before it has loaded
	rig.screen.on[0] = false;
	rig.load();
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string("Updated just now"));
	rig.pass(185);   // nobody looking: it ages
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string("Updated 3 min ago"));
	// another provider has nothing to say yet; the oldest of what has loaded speaks for an All providers view
	CHECK_EQ(rig.hub.updated_text(Provider::RealDebrid, false), std::string());
	CHECK_EQ(rig.hub.updated_text(Provider::RealDebrid, true), std::string("Updated 3 min ago"));
}

TEST(the_library_ages_by_the_clock_it_is_given_and_a_skipped_clock_brings_a_tick_due) {
	Rig rig;
	rig.load();
	rig.source->skip_clock(rig.source->now_ms() / 1000.0 + 1.0, 300.0);   // five minutes pass in a second
	rig.pass(3);
	CHECK_EQ(rig.fresh(), size_t(1));
	int64_t t = 0;
	rig.hub.set_clock([&t] { return t; });
	CHECK_EQ(rig.hub.now_ms(), int64_t(0));
	t = 5000;
	CHECK_EQ(rig.hub.now_ms(), int64_t(5000));
}

TEST(a_sign_out_drops_a_refresh_in_flight_and_what_it_knew) {
	Rig rig;
	rig.load();
	rig.service->slow("list?kind=torrents&limit=250&offset=0&fresh=1", 20.0);
	rig.cloud.add("Too late");
	rig.pass(125);
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.sign_out(Provider::TorBox);
	rig.pass(40);
	CHECK(rig.all().rows.empty());
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string());
	CHECK(rig.toasts.empty());
}


TEST(a_provider_that_fails_is_not_asked_again_at_every_selection_entry_or_return) {
	Rig rig;
	rig.load();
	rig.service->fail("list?kind=torrents&limit=250&offset=0&fresh=1", "TorBox is busy");
	rig.pass(125);   // the tick fails
	CHECK_EQ(rig.fresh(), size_t(1));
	for (int i = 0; i < 6; i++) {   // the rail passed over and the content entered again, a few seconds after the failure
		rig.hub.left();
		rig.frame();
		rig.screen.entered = true;
		rig.hub.came_back();
		rig.frame();
	}
	CHECK_EQ(rig.fresh(), size_t(1));
	rig.pass(60);
	rig.screen.entered = true;   // a minute after the last try: asked again
	rig.frame();
	CHECK_EQ(rig.fresh(), size_t(2));
}

// ---------- a whole reload that fails, and a source that is out of order ----------

TEST(a_whole_reload_that_keeps_failing_still_lets_the_first_page_bring_what_is_new_and_waits_before_it_asks_again) {
	LogCapture log;
	Rig rig(300);   // two pages
	rig.load();
	// the second page never comes: a light refresh does not need it, a whole reload does
	rig.service->fail("list?kind=torrents&limit=250&offset=250&fresh=1", "TorBox is busy");
	rig.cloud.remove(1100);
	rig.pass(955);   // seven light refreshes
	CHECK_EQ(rig.fresh("torrents", 250), size_t(0));
	rig.cloud.add("Brand new");
	rig.pass(100);   // the 15 minutes are over: the first page first, then the whole reload, which fails
	CHECK(has_name(rig.all(), "Brand new"));   // it came with the first page, the reload failing behind it
	CHECK(rig.has_toast("1 new in TorBox"));
	CHECK(has_name(rig.all(), "Item 1100"));   // the list as it was: the deletion is for a reload that works
	CHECK(rig.all().failures.empty() && !rig.all().partial && !rig.all().loading);
	CHECK_EQ(rig.fresh("torrents", 250), size_t(1) + size_t(LibraryHub::kPageRetries));   // the page, and the page asked again at once
	CHECK_EQ(rig.hub.updated_text(Provider::TorBox, false), std::string("Updated 1 min ago"));   // as old as the tick that failed to read whole, not as old as the last whole read (16 min)
	CHECK_EQ(rig.log_lines(log, "whole read failed"), size_t(1));

	// the next ticks bring what is new at once and ask for the whole list again only after the wait: 2 minutes, then 4, 8, ... up to 15
	size_t asked = rig.fresh("torrents", 250);
	const size_t per_read = size_t(1) + size_t(LibraryHub::kPageRetries);
	size_t reads = 1;
	for (int tick = 0; tick < 7; tick++) {
		rig.cloud.add("Tick " + std::to_string(tick));
		rig.pass(120);
		CHECK(has_name(rig.all(), "Tick " + std::to_string(tick)));   // never kept waiting by the failing reload
		reads += (rig.fresh("torrents", 250) - asked) / per_read;
		asked = rig.fresh("torrents", 250);
	}
	// 14 minutes after the first failure. The failure comes a moment after the tick, so the tick after it is too soon (2 minutes), the one
	// after that reads again and fails (4 minutes), and the next read is 8 minutes after that: three reads in all, not one at every tick
	CHECK_EQ(reads, size_t(3));
	CHECK_EQ(asked % per_read, size_t(0));   // every read asked its page the same number of times
	CHECK(rig.log_lines(log, "whole read failed") <= size_t(2));   // a line in ten minutes

	// the service recovers: the next read that is allowed works, and the deletion shows
	rig.service->forget("list?kind=torrents&limit=250&offset=250&fresh=1");
	for (int tick = 0; tick < 8 && has_name(rig.all(), "Item 1100"); tick++)
		rig.pass(120);
	CHECK(!has_name(rig.all(), "Item 1100"));
	// and after a read that worked the wait is forgotten: the next whole read is 15 minutes after it, not a tick after
	const size_t after = rig.fresh("torrents", 250);
	rig.pass(600);
	CHECK_EQ(rig.fresh("torrents", 250), after);
}

TEST(a_failing_page_in_the_middle_of_a_whole_reload_is_asked_again_and_the_reload_goes_on) {
	Rig rig(600);   // three pages
	rig.load();
	rig.cloud.remove(1300);
	rig.pass(955);
	CHECK(has_name(rig.all(), "Item 1300"));
	// the second page fails once, then works
	int answers = 0;
	rig.service->forget("list?kind=torrents");
	rig.service->generate("list?kind=torrents", [&rig, &answers](const Request &r) {
		if (number_in(r.path, "offset") == 250 && answers++ == 0)
			return std::string();   // a 404 stands for the failed page
		return rig.cloud.page(r);
	});
	rig.pass(100);
	CHECK(!has_name(rig.all(), "Item 1300"));   // the reload went on from the page that failed and completed
	CHECK_EQ(rig.fresh("torrents", 0), size_t(8 + 1));   // seven light refreshes, the light page of the due tick and the reload's own first page
	CHECK_EQ(rig.fresh("torrents", 250), size_t(2));      // the failed page and its second asking
}

TEST(a_source_out_of_order_is_read_whole_alone_and_the_others_of_its_provider_keep_their_light_refresh) {
	LogCapture log;
	Rig rig(300);   // torrents: two pages, newest first
	rig.web = Cloud(15, 2000);
	rig.web.oldest_first = true;   // web downloads listed oldest first: fifteen dated rows are enough to see it
	rig.load();
	CHECK_EQ(rig.all().rows.size(), size_t(315));
	rig.cloud.remove(1100);
	rig.web.remove(2005);
	rig.cloud.add("New torrent");
	rig.web.add("New web download");
	rig.pass(125);
	CHECK(has_name(rig.all(), "New torrent"));
	CHECK(has_name(rig.all(), "New web download"));
	CHECK(!has_name(rig.all(), "Item 2005"));    // web downloads are read whole: its deletion shows now
	CHECK(has_name(rig.all(), "Item 1100"));     // torrents are not: a deletion there waits for the whole read every 15 minutes
	CHECK_EQ(rig.fresh("torrents", 250), size_t(0));   // the 300 torrents were not read again
	CHECK(rig.has_toast("2 new in TorBox"));
	// the log says once that web downloads are read whole, and says nothing of torrents
	rig.pass(240);
	CHECK_EQ(rig.log_lines(log, "webdl is not in date order"), size_t(1));
	CHECK_EQ(rig.log_lines(log, "torrents is not in date order"), size_t(0));
	CHECK_EQ(rig.fresh("torrents", 250), size_t(0));
}

TEST(a_source_whose_first_page_found_no_end_to_what_is_new_is_read_whole_alone) {
	Rig rig(100);
	rig.web = Cloud(5, 2000);
	rig.load();
	rig.cloud.add_many(600);   // two pages of the torrents with nothing known on them
	rig.web.remove(2002);      // only a whole read of web downloads would show this
	rig.pass(125);
	CHECK_EQ(rig.all().rows.size(), size_t(700) + size_t(5));
	CHECK(has_name(rig.all(), "Item 2002"));   // web downloads had their first page only
	CHECK_EQ(rig.fresh("torrents", 500), size_t(1));   // the torrents were read whole
}

TEST(a_download_the_user_unrestricted_is_not_news_but_is_listed) {
	Rig rig;
	std::vector<std::string> ids;
	rig.service->generate("rd/torrents", [](const Request &) { return std::string("{\"ok\":true,\"total\":0,\"data\":[]}"); });
	rig.service->generate("rd/downloads", [&ids](const Request &) {
		std::string out = "{\"ok\":true,\"total\":" + std::to_string(ids.size()) + ",\"data\":[";
		for (size_t i = 0; i < ids.size(); i++)
			out += std::string(i ? "," : "") + "{\"id\":\"" + ids[i] + "\",\"filename\":\"" + ids[i] + ".pkg\",\"filesize\":1000,\"link\":\"https://h/" + ids[i] +
			       "\",\"download\":\"https://dl/" + ids[i] + "\",\"generated\":\"2026-12-09T20:00:00.000Z\"}";
		return out + "]}";
	});
	rig.screen.on[0] = false;
	rig.screen.on[1] = true;
	rig.watching = Provider::RealDebrid;
	rig.pass(10);
	ids = {"D2", "D1"};   // the user downloaded two links from the title
	rig.pass(125);
	CHECK_EQ(rig.hub.listing(Provider::RealDebrid, false, "", Sort::DateDesc).rows.size(), size_t(2));
	CHECK(!rig.has_toast("new in"));
}

TEST_MAIN()
