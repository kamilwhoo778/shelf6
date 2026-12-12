// The library hub: loading each provider through the request queue, scope and search, partial failures, stale
// answers, Premiumize groups two at a time, details, and running a Download all.
#include "check.hpp"
#include "fixture_service.hpp"
#include "library_hub.hpp"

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

Snapshot snapshot_with(const std::string &status_file) {
	Snapshot s;
	s.seq = 1;
	s.at_ms = 1000;
	s.daemon.state = DaemonState::Connected;
	json::ParseResult r = json::parse(fixture(status_file));
	s.status.value = r.value;
	s.status.at_ms = 1000;
	return s;
}

struct Rig {
	std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(fixture_dir());
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(snapshot_with("status-signed-in.json"));
	ResultRouter router{*source};
	ToastQueue toasts;
	LibraryHub hub{router, toasts};
	Snapshot snap = snapshot_with("status-signed-in.json");

	Rig() {
		auto svc = service;
		source->respond([svc](const Request &r) { return (*svc)(r); });
		hub.update(snap);
	}
	// time passes: answers arrive and handlers run
	void settle(int steps = 40, double dt = 0.5) {
		for (int i = 0; i < steps; i++) {
			source->tick(dt);
			router.pump();
		}
	}
	size_t count(const std::string &prefix) const {
		size_t n = 0;
		for (const Request &r : service->requests)
			if (r.path.compare(0, prefix.size(), prefix) == 0)
				n++;
		return n;
	}
	void sign_out(Provider p) {
		json::Value status = snap.status.value;
		std::string text = status.dump();
		// flip the one provider's logged_in flag
		const std::string key = std::string("\"") + provider_id(p) + "\":{";
		size_t at = text.find(key);
		size_t flag = text.find("\"logged_in\":true", at);
		text.replace(flag, 16, "\"logged_in\":false");
		snap.status.value = json::parse(text).value;
		hub.update(snap);
	}
	bool has_toast(const std::string &part) const {
		for (const Toast &t : toasts.items())
			if (t.text.find(part) != std::string::npos)
				return true;
		return false;
	}
};

} // namespace

TEST(torbox_loads_three_sources_and_lists_what_is_ready_newest_first) {
	Rig rig;
	CHECK(rig.hub.signed_in(Provider::TorBox));
	CHECK_EQ(rig.hub.folder(), std::string("/data/debrid-manager/downloads"));
	rig.hub.ensure(Provider::TorBox);
	CHECK(rig.hub.listing(Provider::TorBox, false, "", Sort::DateDesc).loading);
	CHECK_EQ(rig.hub.listing(Provider::TorBox, false, "", Sort::DateDesc).status, std::string("Loading your library..."));
	rig.settle();
	const LibraryHub::Listing &l = rig.hub.listing(Provider::TorBox, false, "", Sort::DateDesc);
	CHECK(!l.loading && !l.partial && l.failures.empty());
	CHECK_EQ(l.rows.size(), size_t(11)); // 10 torrents without the one still downloading, 1 web, 1 usenet
	CHECK_EQ(l.status, std::string("11 entries"));
	CHECK_EQ(l.rows[0]->id, std::string("2001")); // the web download of 2026-12-05 is the newest known date
	CHECK_EQ(l.rows.back()->id, std::string("1005")); // no date: last
	// asking again changes nothing and sends nothing
	const size_t before = rig.service->requests.size();
	rig.hub.ensure(Provider::TorBox);
	rig.settle(2);
	CHECK_EQ(rig.service->requests.size(), before);
	// sort changes the listing, not the requests
	CHECK_EQ(rig.hub.listing(Provider::TorBox, false, "", Sort::SizeDesc).rows[0]->id, std::string("1003")); // 48 GB
	CHECK_EQ(rig.service->requests.size(), before);
}

TEST(a_search_keeps_the_entry_whose_file_matched) {
	Rig rig;
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const LibraryHub::Listing &l = rig.hub.listing(Provider::TorBox, false, "PATCH.PKG", Sort::NameAsc);
	CHECK_EQ(l.rows.size(), size_t(1));
	CHECK(l.rows[0]->id == "1001");
	CHECK_EQ(l.status, std::string("1 matching entry"));
	const LibraryHub::Listing &none = rig.hub.listing(Provider::TorBox, false, "zzzz", Sort::NameAsc);
	CHECK(none.rows.empty());
	CHECK_EQ(none.status, std::string("Nothing matches."));
}

TEST(quick_filters_narrow_the_listing_and_the_status_counts_both) {
	Rig rig;
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const size_t all = rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc).rows.size();
	QuickSet ps5;
	ps5.toggle(Quick::Ps5);
	const LibraryHub::Listing &l = rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc, ps5);
	CHECK(!l.rows.empty() && l.rows.size() < all);
	for (const Entry *e : l.rows)
		CHECK(lib::quick_matches(lib::quick_text(*e), ps5));
	CHECK_EQ(l.status, std::to_string(l.rows.size()) + " of " + std::to_string(all) + " entries");
	// with PKG as well, never more; the search narrows it again
	QuickSet both = ps5;
	both.toggle(Quick::Pkg);
	const size_t narrower = rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc, both).rows.size();
	CHECK(narrower <= l.rows.size());
	CHECK(rig.hub.listing(Provider::TorBox, false, "zzzz", Sort::NameAsc, ps5).rows.empty());
	// no filter: the plain count again
	CHECK_EQ(rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc).status, std::to_string(all) + " entries");
}

TEST(all_providers_searches_every_signed_in_provider) {
	Rig rig;
	rig.hub.ensure(Provider::TorBox);
	rig.hub.ensure(Provider::RealDebrid);
	rig.hub.ensure(Provider::Premiumize);
	rig.settle(80);
	const LibraryHub::Listing &all = rig.hub.listing(Provider::TorBox, true, "pkg", Sort::NameAsc);
	bool tb = false, rd = false, pm = false;
	for (const Entry *e : all.rows) {
		tb |= e->provider == Provider::TorBox;
		rd |= e->provider == Provider::RealDebrid;
		pm |= e->provider == Provider::Premiumize;
	}
	CHECK(tb && rd && pm);
	// this provider only: the others stay out
	for (const Entry *e : rig.hub.listing(Provider::RealDebrid, false, "pkg", Sort::NameAsc).rows)
		CHECK(e->provider == Provider::RealDebrid);
	// a signed-out provider is not searched
	rig.sign_out(Provider::RealDebrid);
	for (const Entry *e : rig.hub.listing(Provider::TorBox, true, "pkg", Sort::NameAsc).rows)
		CHECK(e->provider != Provider::RealDebrid);
}

TEST(a_failing_source_leaves_the_others_usable_and_can_be_retried) {
	Rig rig;
	rig.service->fail("list?kind=webdl", "TorBox is not answering");
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const LibraryHub::Listing &l = rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc);
	CHECK_EQ(l.rows.size(), size_t(10)); // torrents and usenet only
	CHECK(l.partial);
	CHECK_EQ(l.failures.size(), size_t(1));
	CHECK(l.failures[0].provider == Provider::TorBox && l.failures[0].source == Source::WebDownloads);
	CHECK_EQ(l.failures[0].message, std::string("TorBox is not answering"));
	CHECK_EQ(l.status, std::string("10 entries loaded so far"));
	// ensure() does not hammer a failed source...
	const size_t n = rig.count("list?kind=webdl");
	rig.hub.ensure(Provider::TorBox);
	rig.settle(2);
	CHECK_EQ(rig.count("list?kind=webdl"), n);
	// ... retry asks again, fresh
	rig.hub.retry(Provider::TorBox, Source::WebDownloads);
	rig.settle();
	CHECK_EQ(rig.count("list?kind=webdl"), n + 1);
	CHECK_EQ(rig.count("list?kind=webdl&limit=100&offset=0&fresh=1"), size_t(1));
}

TEST(a_late_answer_after_a_sign_out_is_dropped) {
	Rig rig;
	rig.service->slow("list?kind=torrents", 4.0);
	rig.hub.ensure(Provider::TorBox);
	rig.settle(2); // 1 s: the webdl and usenet answers are in, torrents is still on its way
	rig.sign_out(Provider::TorBox);
	rig.settle(40);
	CHECK(rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc).rows.empty());
	// signing in again loads afresh
	rig.snap = snapshot_with("status-signed-in.json");
	rig.hub.update(rig.snap);
	rig.service->slow("none", 0);
	rig.hub.ensure(Provider::TorBox);
	rig.settle(40);
	CHECK(rig.hub.listing(Provider::TorBox, false, "", Sort::NameAsc).rows.size() >= 10);
}

TEST(premiumize_groups_are_read_two_at_a_time_and_sizes_fill_in) {
	Rig rig;
	rig.service->slow("pm/folder?id=", 2.0);
	rig.hub.ensure(Provider::Premiumize);
	rig.settle(2); // 1 s: lists are in, the first reads went out
	CHECK_EQ(rig.count("pm/folder?id="), size_t(2)); // four groups, two reads
	const LibraryHub::Listing &mid = rig.hub.listing(Provider::Premiumize, false, "", Sort::NameAsc);
	CHECK(mid.files_pending > 0);
	CHECK(mid.status.find("Loading files for") != std::string::npos);
	rig.settle(60);
	const LibraryHub::Listing &l = rig.hub.listing(Provider::Premiumize, false, "", Sort::NameAsc);
	CHECK_EQ(l.files_pending, 0);
	CHECK(!l.files_failed);
	// cloud: 3 folders + 2 files; the transfer of Aurora is merged, Neon is its own entry, the running one is not ready
	CHECK_EQ(l.rows.size(), size_t(6));
	const Entry *aurora = nullptr, *neon = nullptr;
	for (const Entry *e : l.rows) {
		if (e->id == "fAurora")
			aurora = e;
		if (e->id == "tr2")
			neon = e;
		CHECK(e->id != "tr1");
	}
	CHECK(aurora && neon);
	CHECK(aurora->has_files && aurora->files.size() == 4);
	CHECK_EQ(aurora->size, int64_t(15) * 1073741824 + int64_t(2) * 1073741824 + 800 * 1048576 + 650 * 1048576);
	CHECK_EQ(neon->size, int64_t(7) * 1073741824);
	// a search finds an entry by a file inside its group
	const LibraryHub::Listing &found = rig.hub.listing(Provider::Premiumize, false, "dlc.pack.02", Sort::NameAsc);
	CHECK_EQ(found.rows.size(), size_t(1));
	CHECK_EQ(found.rows[0]->id, std::string("fAurora"));
	// the group's files are its inventory: Download all is possible
	Inventory inv = rig.hub.inventory(*aurora);
	CHECK(inv.known && plan_download_all(*aurora, inv).ok);
	CHECK(!rig.hub.files_state(*aurora).loading);
}

TEST(a_premiumize_group_that_fails_says_so_and_can_be_read_again) {
	Rig rig;
	rig.service->fail("pm/folder?id=fHeist", "Premiumize is busy");
	rig.hub.ensure(Provider::Premiumize);
	rig.settle(60);
	const LibraryHub::Listing &l = rig.hub.listing(Provider::Premiumize, false, "", Sort::NameAsc);
	CHECK(l.files_failed);
	const Entry *heist = nullptr;
	for (const Entry *e : l.rows)
		if (e->id == "fHeist")
			heist = e;
	CHECK(heist != nullptr);
	CHECK_EQ(rig.hub.files_state(*heist).error, std::string("Premiumize is busy"));
	Inventory inv = rig.hub.inventory(*heist);
	CHECK(!inv.known && !inv.error.empty());
	CHECK(!plan_download_all(*heist, inv).ok); // never an incomplete Download all
	const size_t n = rig.count("pm/folder?id=fHeist");
	rig.hub.load_inventory(*heist, true);
	rig.settle(10);
	CHECK(rig.count("pm/folder?id=fHeist") > n);
}

TEST(real_debrid_details_read_the_torrent_info_once) {
	Rig rig;
	rig.hub.ensure(Provider::RealDebrid);
	rig.settle();
	const LibraryHub::Listing &l = rig.hub.listing(Provider::RealDebrid, false, "", Sort::NameAsc);
	CHECK_EQ(l.rows.size(), size_t(3)); // 2 ready torrents and 1 history link; the one downloading is not ready
	const Entry *e = rig.hub.find("realdebrid:rd-torrents:RDT1ABC");
	CHECK(e != nullptr);
	CHECK(!rig.hub.inventory(*e).known);
	rig.hub.load_inventory(*e);
	rig.hub.load_inventory(*e); // twice: one request
	CHECK(rig.hub.inventory(*e).loading);
	rig.settle();
	CHECK_EQ(rig.count("rd/info?id=RDT1ABC"), size_t(1));
	Inventory inv = rig.hub.inventory(*e);
	CHECK(inv.known && inv.files.size() == 2 && inv.paired);
	// a refresh forgets it
	rig.hub.refresh(Provider::RealDebrid);
	CHECK(!rig.hub.inventory(*e).known);
}

TEST(download_all_queues_each_file_to_the_default_folder_and_tells_how_it_went) {
	Rig rig;
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	CHECK(e != nullptr);
	Plan plan = plan_download_all(*e, rig.hub.inventory(*e));
	CHECK(plan.ok);
	rig.hub.start(plan);
	CHECK(rig.has_toast("Adding 3 downloads"));
	rig.settle();
	CHECK_EQ(rig.count("space?folder="), size_t(1));
	CHECK_EQ(rig.count("download"), size_t(3));
	CHECK(rig.has_toast("Queued 3 downloads to /data/debrid-manager/downloads"));
	CHECK_EQ(rig.hub.working(), 0);
	CHECK(rig.source->refreshes >= 1);
	// the downloads carry the folder and the provider's ids
	int seen = 0;
	for (const Request &r : rig.service->requests) {
		if (!r.post || r.path != "download")
			continue;
		seen++;
		bool folder = false, kind = false;
		for (auto &f : r.form) {
			folder |= f.first == "folder" && f.second == "/data/debrid-manager/downloads";
			kind |= f.first == "kind" && f.second == "torrents";
		}
		CHECK(folder && kind);
	}
	CHECK_EQ(seen, 3);
}

TEST(a_download_that_does_not_fit_is_refused_before_anything_is_queued) {
	Rig rig;
	rig.service->body("space", "{\"ok\":true,\"free\":1073741824,\"need\":25769803776,\"fits\":false}");
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	rig.hub.start(plan_download_all(*e, rig.hub.inventory(*e)));
	rig.settle();
	CHECK_EQ(rig.count("download"), size_t(0));
	CHECK(rig.has_toast("Not queued. Not enough space in /data/debrid-manager/downloads: needs 24.0 GB, 1.0 GB free."));
}

TEST(install_is_one_call_and_says_so) {
	Rig rig;
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1002");
	rig.hub.start(plan_install_file(*e, rig.hub.inventory(*e), 0));
	CHECK_EQ(rig.hub.working(), 1);
	rig.settle();
	CHECK_EQ(rig.hub.working(), 0);
	CHECK_EQ(rig.count("install"), size_t(1));
	CHECK(rig.has_toast("Installing PPSA01234_00-BLUEHARBORDEMO00.pkg on the PS5"));
	// a refusal from the service becomes a plain message
	Rig bad;
	bad.service->fail("install", "Another install is running", 409);
	bad.hub.ensure(Provider::TorBox);
	bad.settle();
	const Entry *f = bad.hub.find("torbox:torrents:1002");
	bad.hub.start(plan_install_file(*f, bad.hub.inventory(*f), 0));
	bad.settle();
	CHECK(bad.has_toast("Not started: Another install is running"));
	// a plan that is not ok only warns
	Rig none;
	none.hub.start(Plan());
	CHECK(!none.toasts.empty());
	CHECK_EQ(none.service->requests.size(), size_t(0));
}

TEST(the_date_order_comes_from_the_service_settings) {
	Rig rig;
	CHECK(!rig.hub.month_first());
	rig.service->body("settings", "{\"ok\":true,\"date_order\":1}");
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	CHECK(rig.hub.month_first());
}

TEST(nothing_is_requested_for_a_signed_out_provider) {
	Rig rig;
	rig.snap = snapshot_with("status-signed-out.json");
	rig.hub.update(rig.snap);
	CHECK(!rig.hub.signed_in(Provider::TorBox));
	rig.hub.ensure(Provider::TorBox);
	rig.settle(4);
	CHECK_EQ(rig.service->requests.size(), size_t(0));
}

TEST_MAIN()
