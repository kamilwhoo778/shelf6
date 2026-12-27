// The library hub: loading each provider through the request queue, scope and search, partial failures, stale
// answers, Premiumize groups two at a time, details, and running a Download all.
#include "check.hpp"
#include "fixture_service.hpp"
#include "library_hub.hpp"
#include "logcapture.hpp"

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


// ---- a library of many pages: the service answers each page as the title asks for it (limit and offset in the path) ----

// the value of ?name= (a number) in a request path
int number_in(const std::string &path, const std::string &name) {
	const size_t at = path.find(name + "=");
	return at == std::string::npos ? 0 : std::atoi(path.c_str() + at + name.size() + 1);
}

// TorBox torrents: item i (0 based) is named "<tag> item <i>", the one at `rare_at` "Zebra rarity". A page is `limit` items from `offset`,
// short at the end of the `total`.
std::string torbox_items(const Request &r, int total, char tag = 'A', int rare_at = -1) {
	const int offset = number_in(r.path, "offset"), limit = number_in(r.path, "limit");
	std::string out = "{\"success\":true,\"data\":[";
	bool first = true;
	for (int i = offset; i < total && i < offset + limit; i++) {
		if (!first)
			out += ",";
		first = false;
		const std::string name = i == rare_at ? "Zebra rarity" : std::string(1, tag) + " item " + std::to_string(i);
		out += "{\"id\":" + std::to_string(100000 + i) + ",\"name\":\"" + name + "\",\"size\":1,\"download_present\":true,\"files\":[{\"id\":1,\"name\":\"f\",\"size\":1}]}";
	}
	return out + "]}";
}
std::string empty_torbox() { return "{\"success\":true,\"data\":[]}"; }

// A rig whose TorBox torrents come from `torbox_items`; the web downloads and the usenet are empty
struct PagedRig : Rig {
	int total;
	char tag = 'A';
	PagedRig(int count, int rare_at = -1) : total(count) {
		service->generate("list?kind=webdl", [](const Request &) { return empty_torbox(); });
		service->generate("list?kind=usenet", [](const Request &) { return empty_torbox(); });
		service->generate("list?kind=torrents", [this, rare_at](const Request &r) { return torbox_items(r, total, tag, rare_at); });
	}
	std::vector<int> offsets() const {
		std::vector<int> out;
		for (const Request &r : service->requests)
			if (r.path.compare(0, 20, "list?kind=torrents&l") == 0)
				out.push_back(number_in(r.path, "offset"));
		return out;
	}
	const LibraryHub::Listing &all(const std::string &query = "") { return hub.listing(Provider::TorBox, false, query, Sort::NameAsc); }
};

// the pages of TorBox, and the sizes they shrink to
constexpr int P = lib::kTorBoxPage;
static_assert(P == 250, "the tests are written for pages of 250");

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
	CHECK_EQ(rig.count("list?kind=webdl&limit=250&offset=0&fresh=1"), size_t(1));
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

TEST(a_library_loads_again_after_signing_in_again) {
	Rig rig;
	auto refused = [&](bool on) {
		std::string text = snapshot_with("status-signed-in.json").status.value.dump();
		if (on)
			text.insert(text.find("\"logged_in\"", text.find("\"realdebrid\":{")), "\"refused\":true,");
		rig.snap.status.value = json::parse(text).value;
		rig.hub.update(rig.snap);
	};
	rig.hub.ensure(Provider::RealDebrid);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const size_t asked = rig.count("rd/torrents"), other = rig.count("list?kind=torrents");
	refused(true);
	CHECK(rig.hub.refused(Provider::RealDebrid) && !rig.hub.refused(Provider::TorBox) && rig.hub.signed_in(Provider::RealDebrid));
	refused(false);
	CHECK(!rig.hub.refused(Provider::RealDebrid));
	CHECK(rig.hub.listing(Provider::RealDebrid, false, "", Sort::NameAsc).rows.empty());   // it may be another account
	rig.hub.ensure(Provider::RealDebrid);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	CHECK_EQ(rig.count("rd/torrents"), asked + 1);
	CHECK_EQ(rig.count("list?kind=torrents"), other);
	CHECK_EQ(rig.hub.listing(Provider::RealDebrid, false, "", Sort::NameAsc).rows.size(), size_t(3));
}

TEST(a_list_refused_with_401_has_the_status_looked_at) {
	Rig rig;
	rig.service->fail("ad/magnets", "the key is not valid", 401);
	const int before = rig.source->refreshes;
	rig.hub.ensure(Provider::AllDebrid);
	rig.settle();
	CHECK_EQ(rig.source->refreshes, before + 1);
	rig.service->fail("rd/torrents", "Real-Debrid is busy", 502);
	rig.hub.ensure(Provider::RealDebrid);
	rig.settle();
	CHECK_EQ(rig.source->refreshes, before + 1);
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

TEST(opening_an_alldebrid_torrent_without_files_asks_for_them) {
	Rig rig;
	rig.hub.ensure(Provider::AllDebrid);
	rig.settle();
	CHECK_EQ(rig.hub.listing(Provider::AllDebrid, false, "", Sort::NameAsc).rows.size(), size_t(5)); // 3 ready torrents and 2 saved links
	const Entry *known = rig.hub.find("alldebrid:ad-magnets:56790");
	CHECK(known != nullptr && rig.hub.inventory(*known).known);
	rig.hub.load_inventory(*known);
	rig.settle();
	CHECK_EQ(rig.count("ad/files"), size_t(0)); // the list had its files
	const Entry *e = rig.hub.find("alldebrid:ad-magnets:77001");
	CHECK(e != nullptr && !rig.hub.inventory(*e).known);
	rig.service->fail("ad/files", "AllDebrid is busy: try again in a minute");
	rig.hub.load_inventory(*e);
	CHECK(rig.hub.inventory(*e).loading);
	rig.settle();
	CHECK_EQ(rig.hub.inventory(*e).error, std::string("AllDebrid is busy: try again in a minute"));
	rig.service->forget("ad/files");
	rig.hub.load_inventory(*e, true);
	rig.hub.load_inventory(*e, true); // twice: one request
	rig.settle();
	CHECK_EQ(rig.count("ad/files?id=77001"), size_t(2));
	CHECK(rig.hub.inventory(*e).known && rig.hub.inventory(*e).files.size() == 2);
	// signing out forgets it
	rig.sign_out(Provider::AllDebrid);
	CHECK(rig.hub.find("alldebrid:ad-magnets:77001") == nullptr);
	rig.snap = snapshot_with("status-signed-in.json");
	rig.hub.update(rig.snap);
	rig.hub.ensure(Provider::AllDebrid);
	rig.settle();
	CHECK(!rig.hub.inventory(*rig.hub.find("alldebrid:ad-magnets:77001")).known);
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

namespace {

// The service's answer about room: the folder it is asked about holds nothing, /mnt/usb0 (200 GB) and /mnt/ext0 (500 GB) hold
// it, /mnt/usb1 (4 GB) does not; any folder on /mnt/usb2 holds it too (the folder picker's)
std::string room_for(const Request &r) {
	const auto about = [&](const char *folder) { return r.path.find(std::string("folder=") + folder) != std::string::npos; };
	if (about("%2Fmnt%2Fusb0%2F") || about("%2Fmnt%2Fext0%2F") || about("%2Fmnt%2Fusb2%2F"))
		return "{\"ok\":true,\"free\":214748364800,\"free_now\":214748364800,\"need\":25769803776,\"fits\":true,\"why\":\"\"}";
	return "{\"ok\":true,\"free\":1073741824,\"free_now\":1342177280,\"pending\":268435456,\"need\":25769803776,\"fits\":false,\"why\":\"space\","
	       "\"root\":\"/data\",\"drives\":["
	       "{\"root\":\"/mnt/usb0\",\"folder\":\"/mnt/usb0/debrid-manager/downloads\",\"free\":214748364800,\"need\":25769803776,\"fits\":true},"
	       "{\"root\":\"/mnt/usb1\",\"folder\":\"/mnt/usb1/debrid-manager/downloads\",\"free\":4294967296,\"need\":25769803776,\"fits\":false},"
	       "{\"root\":\"/mnt/ext0\",\"folder\":\"/mnt/ext0/debrid-manager/downloads\",\"free\":536870912000,\"need\":25769803776,\"fits\":true}]}";
}

// The folders the "download" posts of a rig went to
std::vector<std::string> download_folders(const Rig &rig) {
	std::vector<std::string> out;
	for (const Request &r : rig.service->requests)
		if (r.post && r.path == "download")
			for (const auto &f : r.form)
				if (f.first == "folder")
					out.push_back(f.second);
	return out;
}

} // namespace

TEST(a_download_that_does_not_fit_asks_where_instead_of_giving_up) {
	Rig rig;
	rig.service->generate("space", room_for);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	CHECK(rig.hub.space_offer() == nullptr);
	rig.hub.start(plan_download_all(*e, rig.hub.inventory(*e)));
	rig.settle();
	CHECK_EQ(rig.count("download"), size_t(0));          // nothing was queued
	CHECK(!rig.has_toast("Not queued. Not enough space"));   // and no refusal either: a question
	CHECK_EQ(rig.hub.working(), 0);
	const SpaceOffer *offer = rig.hub.space_offer();
	CHECK(offer != nullptr);
	if (!offer)
		return;
	CHECK_EQ(offer->heading, std::string("Not enough space"));
	CHECK_EQ(offer->body, std::string("It needs 24.0 GB, and Internal storage has 1.0 GB free."));
	// only the drives that hold it, the roomiest first (the 4 GB one does not hold it)
	CHECK_EQ(offer->choices.size(), size_t(2));
	CHECK_EQ(offer->choices[0].label, std::string("Extended drive 0"));
	CHECK_EQ(offer->choices[0].detail, std::string("500 GB free"));
	CHECK_EQ(offer->choices[1].label, std::string("USB 0"));
	CHECK(!rig.hub.space_offer_title().empty());
}

TEST(choosing_a_drive_queues_everything_in_that_drives_folder) {
	Rig rig;
	rig.service->generate("space", room_for);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	rig.hub.start(plan_download_all(*e, rig.hub.inventory(*e)));
	rig.settle();
	CHECK(rig.hub.space_offer() != nullptr);
	rig.hub.choose_space(1);   // USB 0
	CHECK(rig.hub.space_offer() == nullptr);
	rig.settle();
	CHECK_EQ(rig.count("download"), size_t(3));
	for (const std::string &folder : download_folders(rig))
		CHECK_EQ(folder, std::string("/mnt/usb0/debrid-manager/downloads"));
	CHECK(rig.has_toast("Queued 3 downloads to /mnt/usb0/debrid-manager/downloads"));
	CHECK(rig.hub.space_offer() == nullptr);
}

TEST(when_no_drive_has_room_the_folder_picker_is_what_is_left) {
	Rig rig;
	// every other drive is short too
	rig.service->generate("space", [](const Request &r) {
		if (r.path.find("%2Fmnt%2Fusb2%2F") != std::string::npos)
			return room_for(r);
		return std::string("{\"ok\":true,\"free\":1073741824,\"need\":25769803776,\"fits\":false,\"why\":\"space\",\"root\":\"/data\",\"drives\":["
		                   "{\"root\":\"/mnt/usb0\",\"folder\":\"/mnt/usb0/dl\",\"free\":10737418240,\"need\":25769803776,\"fits\":false}]}");
	});
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	rig.hub.start(plan_download_all(*e, rig.hub.inventory(*e)));
	rig.settle();
	const SpaceOffer *offer = rig.hub.space_offer();
	CHECK(offer != nullptr && offer->choices.empty());
	if (!offer)
		return;
	CHECK_EQ(offer->none, std::string("USB 0 has the most room and would still need 14.0 GB more."));
	rig.hub.choose_space(0);   // nothing to choose: ignored
	CHECK(rig.hub.space_offer() != nullptr);
	rig.hub.choose_space_folder("/mnt/usb2/Downloads");   // the folder picker's folder
	rig.settle();
	CHECK_EQ(rig.count("download"), size_t(3));
	for (const std::string &folder : download_folders(rig))
		CHECK_EQ(folder, std::string("/mnt/usb2/Downloads"));
	CHECK(rig.hub.space_offer() == nullptr);
}

TEST(cancelling_the_question_queues_nothing) {
	Rig rig;
	rig.service->generate("space", room_for);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	rig.hub.start(plan_download_all(*e, rig.hub.inventory(*e)));
	rig.settle();
	CHECK(rig.hub.space_offer() != nullptr);
	rig.hub.dismiss_space();
	CHECK(rig.hub.space_offer() == nullptr);
	rig.settle();
	CHECK_EQ(rig.count("download"), size_t(0));
	CHECK(rig.has_toast("Not queued"));
}

TEST(a_download_the_service_refuses_after_the_check_said_yes_is_asked_about_too) {
	// the room changed between the check and the download (a race): the service says no on the first download
	Rig rig;
	rig.service->body("space", "{\"ok\":true,\"free\":9999999999999,\"need\":1,\"fits\":true}");
	rig.service->body("download", "{\"ok\":false,\"nospace\":true,\"error\":\"not enough space on this drive: needs 8.0 GB, 1.0 GB free\"}", 507);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1001");
	rig.hub.start(plan_download_all(*e, rig.hub.inventory(*e)));
	rig.settle();
	// it asked the service where else the rest could go, and offers what is left
	CHECK_EQ(rig.count("download"), size_t(1));
	const SpaceOffer *offer = rig.hub.space_offer();
	CHECK(offer != nullptr);
	if (!offer)
		return;
	CHECK(offer->body.find("not enough space on this drive") != std::string::npos);   // the service's own words, as the answer said it fits
}

TEST(an_install_is_checked_then_waits_for_the_player) {
	Rig rig;
	rig.service->body("install/check", "{\"ok\":true,\"kind\":\"base\",\"title_id\":\"PPSA01234\",\"refuse\":null,\"questions\":[{\"code\":\"older\",\"text\":\"Version 02.000 is installed.\"}]}");
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1002");
	CHECK(rig.hub.install() == nullptr);
	rig.hub.begin_install(plan_install_file(*e, rig.hub.inventory(*e), 0));
	CHECK(rig.hub.install() && rig.hub.install()->checking());
	rig.settle();
	CHECK_EQ(rig.count("install/check"), size_t(1));
	CHECK(rig.hub.install() && rig.hub.install()->ready());
	CHECK_EQ(rig.hub.install()->notes().size(), size_t(1));
	CHECK_EQ(rig.count("install"), size_t(1));   // the check only: nothing is installed before the player says so
	CHECK_EQ(rig.hub.working(), 0);
	rig.hub.confirm_install();
	CHECK_EQ(rig.hub.working(), 1);
	rig.settle();
	CHECK_EQ(rig.hub.working(), 0);
	CHECK_EQ(rig.count("install"), size_t(2));
	CHECK(rig.hub.install() == nullptr);   // the dialog has nothing left to show
	CHECK(rig.has_toast("Installing PPSA01234_00-BLUEHARBORDEMO00.pkg on the PS5"));
	// a refusal from the service becomes a plain message
	Rig bad;
	bad.service->body("install/check", "{\"ok\":true,\"refuse\":null,\"questions\":[]}");
	bad.service->fail("install", "This package is already in the list.", 409);
	bad.hub.ensure(Provider::TorBox);
	bad.settle();
	const Entry *f = bad.hub.find("torbox:torrents:1002");
	bad.hub.begin_install(plan_install_file(*f, bad.hub.inventory(*f), 0));
	bad.settle();
	bad.hub.confirm_install();
	bad.settle();
	CHECK(bad.has_toast("Not started: This package is already in the list."));
	// a plan that is not ok only warns
	Rig none;
	none.hub.start(Plan());
	none.hub.begin_install(Plan());
	CHECK(!none.toasts.empty() && none.hub.install() == nullptr);
	CHECK_EQ(none.service->requests.size(), size_t(0));
}

TEST(leaving_the_install_dialog) {
	Rig rig;
	rig.service->slow("install", 3.0);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1002");
	const Plan plan = plan_install_file(*e, rig.hub.inventory(*e), 0);
	// before the yes: nothing is installed, and an answer that comes later does nothing
	rig.hub.begin_install(plan);
	rig.settle(1);
	rig.hub.leave_install();
	CHECK(rig.hub.install() == nullptr);
	rig.settle();
	CHECK_EQ(rig.count("install"), size_t(1));
	CHECK(rig.hub.install() == nullptr);
	Rig gone;   // not even when that answer is that the service is not there
	gone.service->slow("install", 3.0);
	gone.service->fail("install", "No service.", 503);
	gone.hub.begin_install(plan);
	gone.settle(1);
	gone.hub.leave_install();
	gone.settle();
	CHECK(gone.toasts.empty());
	// after it: the packages are still added, and a toast tells how it went
	rig.hub.begin_install(plan);
	rig.settle();
	rig.hub.confirm_install();
	rig.settle(1);
	rig.hub.leave_install();
	CHECK(rig.hub.install() == nullptr);
	CHECK_EQ(rig.hub.working(), 1);
	rig.settle();
	CHECK_EQ(rig.hub.working(), 0);
	CHECK(rig.has_toast("Installing PPSA01234_00-BLUEHARBORDEMO00.pkg on the PS5"));
}

TEST(an_installer_that_is_not_there_can_be_tried_again) {
	Rig rig;
	rig.service->body("install/check", "{\"ok\":true,\"refuse\":null,\"questions\":[]}");
	rig.service->fail("install", "The payload loader (port 9021) is not running.", 503);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const Entry *e = rig.hub.find("torbox:torrents:1002");
	rig.hub.begin_install(plan_install_file(*e, rig.hub.inventory(*e), 0));
	rig.settle();
	rig.hub.confirm_install();
	rig.settle();
	// it stays, for the dialog to show why
	CHECK(rig.hub.install() && rig.hub.install()->stopped() && rig.hub.install()->no_helper());
	CHECK_EQ(rig.hub.working(), 0);
	rig.service->forget("install");
	rig.hub.retry_install();
	rig.settle();
	CHECK(rig.hub.install() == nullptr);
	CHECK(rig.has_toast("Installing PPSA01234_00-BLUEHARBORDEMO00.pkg on the PS5"));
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


// ---- the whole library comes by itself: every page, no button ----

TEST(every_page_of_a_library_loads_without_any_user_action) {
	PagedRig rig(2 * P + P / 2);   // a page, a page and half a page
	rig.hub.ensure(Provider::TorBox);
	rig.settle(1, 0.5);   // the first page is in, the second is asked for
	CHECK(rig.all().fetching);
	CHECK_EQ(rig.all().rows.size(), size_t(P));
	CHECK_EQ(rig.all().status, std::to_string(P) + " entries loaded so far");
	rig.settle();
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(l.rows.size(), size_t(2 * P + P / 2));
	CHECK(!l.fetching && !l.loading && !l.partial && !l.capped && l.failures.empty());
	CHECK_EQ(l.fetched, size_t(2 * P + P / 2));
	CHECK_EQ(l.status, std::to_string(2 * P + P / 2) + " entries");
	const std::vector<int> asked = rig.offsets();
	CHECK_EQ(asked.size(), size_t(3));   // one request per page, nothing twice
	CHECK(asked.size() == 3 && asked[0] == 0 && asked[1] == P && asked[2] == 2 * P);
	CHECK_EQ(rig.count("list?kind=torrents&limit=250&offset=500"), size_t(1));
	// done is done: more frames ask for nothing
	const size_t before = rig.service->requests.size();
	rig.hub.ensure(Provider::TorBox);
	rig.settle(10);
	CHECK_EQ(rig.service->requests.size(), before);
}

TEST(one_request_per_source_is_in_flight_at_a_time) {
	PagedRig rig(7 * P / 2);
	rig.service->slow("list?kind=torrents", 2.0);
	rig.hub.ensure(Provider::TorBox);
	for (int i = 0; i < 40; i++) {
		rig.settle(1, 0.25);
		size_t inflight = 0;
		// requests the service saw whose answer has not been delivered: the router knows
		inflight = rig.router.pending();
		CHECK(inflight <= 4);   // the three sources and the settings read, never two pages of one source
	}
	CHECK_EQ(rig.all().rows.size(), size_t(7 * P / 2));
	CHECK_EQ(rig.offsets().size(), size_t(4));
}

TEST(a_search_typed_after_the_first_page_finds_an_item_only_the_last_page_has) {
	PagedRig rig(2 * P + P / 2, 2 * P + 50);   // "Zebra rarity" is on page 3
	rig.service->slow("list?kind=torrents&limit=250&offset=500", 6.0);
	rig.hub.ensure(Provider::TorBox);
	rig.settle(6, 0.5);   // pages 1 and 2 are in, page 3 is on its way
	CHECK_EQ(rig.all().rows.size(), size_t(2 * P));
	const LibraryHub::Listing &none = rig.all("zebra");
	CHECK(none.rows.empty() && none.fetching);
	CHECK_EQ(none.status, std::string("No matches so far."));   // short: it sits beside the filter chips
	rig.settle(20, 0.5);
	const LibraryHub::Listing &found = rig.all("zebra");   // the same search, live: nothing was typed again
	CHECK_EQ(found.rows.size(), size_t(1));
	CHECK(found.rows.size() == 1 && found.rows[0]->name == "Zebra rarity");
	CHECK(!found.fetching);
	CHECK_EQ(found.status, std::string("1 matching entry"));
}

TEST(a_failed_page_stops_the_chain_keeps_what_is_loaded_and_retry_goes_on_from_it) {
	PagedRig rig(2 * P + P / 2);
	rig.service->fail("list?kind=torrents&limit=250&offset=250", "TorBox is not answering");
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(l.rows.size(), size_t(P));   // page 1 stays
	CHECK(!l.fetching && l.partial);
	CHECK_EQ(l.failures.size(), size_t(1));
	CHECK(l.failures.size() == 1 && l.failures[0].source == Source::Torrents && l.failures[0].message == "TorBox is not answering");
	CHECK_EQ(l.status, std::to_string(P) + " entries loaded so far");
	CHECK_EQ(rig.offsets().size(), size_t(2));   // page 3 was not asked for
	// ensure() does not hammer a source that failed
	rig.hub.ensure(Provider::TorBox);
	rig.settle(4);
	CHECK_EQ(rig.offsets().size(), size_t(2));
	// Retry: the page that failed, then the rest; page 1 is not read again
	rig.service->forget("list?kind=torrents&limit=250&offset=250");
	rig.hub.retry(Provider::TorBox, Source::Torrents);
	CHECK(rig.all().fetching);
	rig.settle();
	CHECK_EQ(rig.all().rows.size(), size_t(2 * P + P / 2));
	CHECK(rig.all().failures.empty() && !rig.all().fetching);
	const std::vector<int> asked = rig.offsets();
	CHECK_EQ(asked.size(), size_t(4));
	CHECK(asked.size() == 4 && asked[0] == 0 && asked[1] == P && asked[2] == P && asked[3] == 2 * P);
	// the other sources were never asked again
	CHECK_EQ(rig.count("list?kind=webdl"), size_t(1));
}

TEST(refresh_goes_on_from_the_failed_page_of_a_source_that_stopped_and_starts_over_for_the_others) {
	PagedRig rig(2 * P + P / 2);
	rig.service->fail("list?kind=torrents&limit=250&offset=250", "TorBox is not answering");
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	rig.service->forget("list?kind=torrents&limit=250&offset=250");
	rig.hub.refresh(Provider::TorBox);
	rig.settle();
	CHECK_EQ(rig.all().rows.size(), size_t(2 * P + P / 2));
	const std::vector<int> asked = rig.offsets();
	CHECK(asked.size() == 4 && asked[2] == P && asked[3] == 2 * P);   // from the failed page, not from 0
	CHECK_EQ(rig.count("list?kind=webdl"), size_t(2));                   // webdl was complete: asked again from the start
}

TEST(the_page_bound_stops_the_chain_and_says_so_once) {
	LogCapture log;
	PagedRig rig(110000);   // more than the bound
	rig.hub.ensure(Provider::TorBox);
	rig.settle(1600, 0.25);
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(rig.offsets().size(), lib::kMaxItems / P);
	CHECK_EQ(l.rows.size(), lib::kMaxItems);   // 100,000 items, 400 pages of 250
	CHECK(l.capped && !l.fetching && l.partial && l.failures.empty());
	int said = 0;
	for (const std::string &line : log.all())
		if (line.find("torrents stopped at 400 pages (100000 items)") != std::string::npos)
			said++;
	CHECK_EQ(said, 1);
	// nothing goes on by itself, and Refresh starts the count again
	const size_t before = rig.service->requests.size();
	rig.settle(8);
	CHECK_EQ(rig.service->requests.size(), before);
	rig.hub.refresh(Provider::TorBox);
	rig.settle(8, 0.25);
	CHECK(rig.offsets().size() > lib::kMaxItems / P);
	CHECK(!rig.all().capped);
}

TEST(a_refresh_during_the_chain_starts_over_without_mixing_pages) {
	PagedRig rig(7 * P / 2);
	rig.service->slow("list?kind=torrents&limit=250&offset=250", 3.0);
	rig.hub.ensure(Provider::TorBox);
	rig.settle(2, 0.5);   // page 1 is in, page 2 (old data) is on its way
	CHECK_EQ(rig.all().rows.size(), size_t(P));
	rig.tag = 'B';        // the library changed on the service
	rig.hub.refresh(Provider::TorBox);
	rig.settle(60, 0.5);
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(l.rows.size(), size_t(7 * P / 2));
	int old_items = 0;
	for (const Entry *e : l.rows)
		if (e->name.compare(0, 1, "A") == 0)
			old_items++;
	CHECK_EQ(old_items, 0);   // the page that was in flight was dropped; nothing of the first chain is left
	CHECK(!l.fetching && l.failures.empty());
	// the first chain's page 3 was never asked for: the answer of its page 2 was dropped
	const std::vector<int> asked = rig.offsets();
	CHECK_EQ(asked.size(), size_t(6));   // 0 and P of the first chain, then all four pages again
	CHECK(asked.size() == 6 && asked[0] == 0 && asked[1] == P && asked[2] == 0 && asked[3] == P && asked[4] == 2 * P && asked[5] == 3 * P);
}

TEST(a_sign_out_during_the_chain_cancels_it) {
	PagedRig rig(7 * P / 2);
	rig.service->slow("list?kind=torrents&limit=250&offset=250", 3.0);
	rig.hub.ensure(Provider::TorBox);
	rig.settle(2, 0.5);
	rig.sign_out(Provider::TorBox);
	rig.settle(40, 0.5);
	CHECK(rig.all().rows.empty());
	CHECK_EQ(rig.offsets().size(), size_t(2));   // the answer that arrived late started nothing
}

TEST(real_debrid_pages_by_number_by_itself) {
	Rig rig;
	auto page_of = [](const Request &r, const std::string &id, int total) {
		const int page = number_in(r.path, "page"), limit = number_in(r.path, "limit");
		std::string out = "{\"ok\":true,\"total\":" + std::to_string(total) + ",\"data\":[";
		bool first = true;
		for (int i = (page - 1) * limit; i < total && i < page * limit; i++) {
			if (!first)
				out += ",";
			first = false;
			out += "{\"id\":\"" + id + std::to_string(i) + "\",\"filename\":\"rd " + std::to_string(i) + "\",\"status\":\"downloaded\",\"links\":[\"l\"]}";
		}
		return out + "]}";
	};
	rig.service->generate("rd/torrents", [&](const Request &r) { return page_of(r, "T", 2300); });
	rig.service->generate("rd/downloads", [](const Request &) { return std::string("{\"ok\":true,\"total\":0,\"data\":[]}"); });
	rig.hub.ensure(Provider::RealDebrid);
	rig.settle();
	CHECK_EQ(rig.hub.listing(Provider::RealDebrid, false, "", Sort::NameAsc).rows.size(), size_t(2300));
	CHECK_EQ(rig.count("rd/torrents?limit=100&page="), size_t(23));
	CHECK_EQ(rig.count("rd/torrents?limit=100&page=23"), size_t(1));
	CHECK_EQ(rig.count("rd/torrents"), size_t(23));
}

TEST(five_thousand_items_load_page_by_page_and_the_listing_is_built_once_per_change) {
	PagedRig rig(5000);
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(l.rows.size(), size_t(5000));
	const uint64_t revision = l.revision;
	// asking again, frame after frame, is a cache hit: the same listing, the same revision
	for (int i = 0; i < 100; i++)
		CHECK(&rig.all() == &l && rig.all().revision == revision);
	// the details panel looks its entry up by key every frame: by an index, not a walk, and still right after the pages moved things
	const Entry *last = rig.hub.find("torbox:torrents:104999");
	CHECK(last != nullptr && last->name == "A item 4999");
	CHECK(rig.hub.find("torbox:torrents:100000") != nullptr);
	CHECK(rig.hub.find("torbox:torrents:999999") == nullptr);
	rig.tag = 'B';
	rig.hub.refresh(Provider::TorBox);
	rig.settle();
	const Entry *again = rig.hub.find("torbox:torrents:104999");
	CHECK(again != nullptr && again->name == "B item 4999");
	CHECK_EQ(rig.all().rows.size(), size_t(5000));   // replaced, not added to
}

// ---- a library of big packs: a page too large is asked for again, smaller ----

namespace {
// every "A item i" for i in [0, n) once, and nothing else
bool exactly_the_items(const LibraryHub::Listing &l, int n) {
	if (l.rows.size() != static_cast<size_t>(n))
		return false;
	std::vector<bool> seen(static_cast<size_t>(n), false);
	for (const Entry *e : l.rows) {
		const int i = std::atoi(e->name.c_str() + 7);   // "A item <i>"
		if (i < 0 || i >= n || seen[static_cast<size_t>(i)])
			return false;
		seen[static_cast<size_t>(i)] = true;
	}
	return true;
}
// the (offset, limit) of every TorBox torrents request, in order
std::vector<std::pair<int, int>> torrent_asks(const PagedRig &rig) {
	std::vector<std::pair<int, int>> out;
	for (const Request &r : rig.service->requests)
		if (r.path.compare(0, 20, "list?kind=torrents&l") == 0)
			out.emplace_back(number_in(r.path, "offset"), number_in(r.path, "limit"));
	return out;
}
} // namespace

TEST(a_250_item_page_that_is_too_large_loads_as_125_item_pages_with_no_gap_and_no_repeat) {
	LogCapture log;
	PagedRig rig(1100);
	rig.service->too_large("list?kind=torrents", 125);   // 250 does not fit, 125 does
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	const LibraryHub::Listing &l = rig.all();
	CHECK(exactly_the_items(l, 1100));
	CHECK(!l.fetching && !l.partial && l.failures.empty());
	CHECK_EQ(l.status, std::string("1100 entries"));
	const auto asks = torrent_asks(rig);
	CHECK_EQ(asks.size(), size_t(1 + 9));   // the 250 that was too large, then 9 pages of 125 (the last is 100)
	CHECK(asks[0] == std::make_pair(0, 250) && asks[1] == std::make_pair(0, 125) && asks[2] == std::make_pair(125, 125));
	CHECK(asks.back() == std::make_pair(1000, 125));
	int too_big = 0;
	for (const auto &a : asks)
		if (a.second > 125)
			too_big++;
	CHECK_EQ(too_big, 1);   // it learned: no page went back to 250
	int said = 0;
	for (const std::string &line : log.all())
		if (line.find("torrents answer too large, asking for 125 items a page") != std::string::npos)
			said++;
	CHECK_EQ(said, 1);
	// a refresh starts at the full page again (the library may have changed) and learns again
	rig.hub.refresh(Provider::TorBox);
	rig.settle();
	CHECK(exactly_the_items(rig.all(), 1100));
	const auto again = torrent_asks(rig);
	CHECK(again.size() == asks.size() * 2 && again[asks.size()] == std::make_pair(0, 250));
}

TEST(pages_that_get_too_large_half_way_through_go_on_from_where_they_were_with_nothing_lost) {
	PagedRig rig(1000);
	rig.service->too_large("list?kind=torrents", 62, 500);   // the packs get big from row 500: 250, 125 and even 62 do not all fit
	rig.hub.ensure(Provider::TorBox);
	rig.settle(60);
	const LibraryHub::Listing &l = rig.all();
	CHECK(exactly_the_items(l, 1000));   // rows 0..499 as two pages of 250, the rest as pages of 62: no repeat, no gap
	CHECK(l.failures.empty() && !l.fetching);
	const auto asks = torrent_asks(rig);
	CHECK(asks[0] == std::make_pair(0, 250) && asks[1] == std::make_pair(250, 250) && asks[2] == std::make_pair(500, 250));
	CHECK(asks[3] == std::make_pair(500, 125) && asks[4] == std::make_pair(500, 62) && asks[5] == std::make_pair(562, 62));
}

TEST(a_page_that_is_too_large_at_31_items_shows_the_failure_and_keeps_what_is_loaded) {
	PagedRig rig(1000);
	rig.service->too_large("list?kind=torrents", 0, 250);   // nothing fits from row 250 on
	rig.hub.ensure(Provider::TorBox);
	rig.settle(20);
	const LibraryHub::Listing &l = rig.all();
	CHECK_EQ(l.rows.size(), size_t(250));   // the first page stays
	CHECK(!l.fetching && l.partial);
	CHECK(l.failures.size() == 1 && l.failures[0].source == Source::Torrents && l.failures[0].message == "The service's answer is too large");
	const auto asks = torrent_asks(rig);
	CHECK_EQ(asks.size(), size_t(1 + 4));   // page 1, then 250, 125, 62, 31 from row 250: and no further
	CHECK(asks[1] == std::make_pair(250, 250) && asks[2] == std::make_pair(250, 125) && asks[3] == std::make_pair(250, 62) && asks[4] == std::make_pair(250, 31));
	// the chain stopped; the library is not asked again by itself
	rig.hub.ensure(Provider::TorBox);
	rig.settle(10);
	CHECK_EQ(torrent_asks(rig).size(), size_t(5));
	// once the packs fit, Retry goes on from the failed row at the size it ended at, and loads the rest
	rig.service->forget("list?kind=torrents");
	rig.service->generate("list?kind=torrents", [&rig](const Request &r) { return torbox_items(r, rig.total, rig.tag); });
	rig.hub.retry(Provider::TorBox, Source::Torrents);
	rig.settle(60);
	CHECK(exactly_the_items(rig.all(), 1000));
	CHECK(rig.all().failures.empty());
	CHECK(torrent_asks(rig)[5] == std::make_pair(250, 31));
}

TEST(real_debrid_pages_that_are_too_large_come_again_smaller_and_the_library_is_whole) {
	Rig rig;
	constexpr int total = 2300;
	auto page_of = [](const Request &r) {
		const int page = number_in(r.path, "page"), limit = number_in(r.path, "limit");
		std::string out = "{\"ok\":true,\"total\":" + std::to_string(total) + ",\"data\":[";
		bool first = true;
		for (int i = (page - 1) * limit; i < total && i < page * limit; i++) {
			if (!first)
				out += ",";
			first = false;
			out += "{\"id\":\"T" + std::to_string(i) + "\",\"filename\":\"A item " + std::to_string(i) + "\",\"status\":\"downloaded\",\"links\":[\"l\"]}";
		}
		return out + "]}";
	};
	rig.service->too_large("rd/torrents", 31, 1000);
	rig.service->generate("rd/torrents", page_of);
	rig.service->generate("rd/downloads", [](const Request &) { return std::string("{\"ok\":true,\"total\":0,\"data\":[]}"); });
	rig.hub.ensure(Provider::RealDebrid);
	rig.settle(100);
	const LibraryHub::Listing &l = rig.hub.listing(Provider::RealDebrid, false, "", Sort::NameAsc);
	CHECK(exactly_the_items(l, total));   // page 33 of 31 repeats 8 rows at the boundary
	CHECK(l.failures.empty() && !l.fetching);
	CHECK_EQ(rig.count("rd/torrents?limit=100&page=11"), size_t(1));
	CHECK_EQ(rig.count("rd/torrents?limit=31&page=33"), size_t(1));
}

// ---- a search result that was added: it opens as an item of the library, whether the library was ever read or not ----
const char *const kAddedTorrent =
    R"({"ok":true,"provider":"torbox","id":"5005","added":true,"data":{"id":5005,"name":"Retro Collection","size":300,"created_at":"2026-12-26T14:07:00Z",)"
    R"("download_state":"cached","download_present":true,"download_finished":true,"files":[)"
    R"({"id":0,"name":"Retro Collection/Games.7z","short_name":"Games.7z","size":100},)"
    R"({"id":1,"name":"Retro Collection/Soft/Loader.pkg","short_name":"Loader.pkg","size":100},)"
    R"({"id":2,"name":"Retro Collection/Soft/Player.pkg","short_name":"Player.pkg","size":100}]}})";

TEST(an_added_result_opens_with_all_its_files_without_a_library) {
	Rig rig;
	const std::string key = rig.hub.open_added(Provider::TorBox, json::parse(kAddedTorrent).value);
	CHECK_EQ(key, "torbox:torrents:5005");
	const Entry *e = rig.hub.find(key);
	CHECK(e != nullptr);
	CHECK(capabilities(*e).multiple && capabilities(*e).zip);
	const Inventory inv = rig.hub.inventory(*e);
	CHECK(inv.known);
	CHECK_EQ(inv.files.size(), size_t(3));
	CHECK_EQ(plan_download_all(*e, inv).jobs.size(), size_t(3));
	CHECK_EQ(plan_download_file(*e, inv, 1).jobs.size(), size_t(1));
	// either package can be chosen, and it is that one that is installed
	const Plan second = plan_install_file(*e, inv, 2);
	CHECK(second.ok);
	CHECK_EQ(second.installs[0].id, "5005");
	CHECK_EQ(second.installs[0].file_id, "2");
	CHECK_EQ(rig.count("list"), size_t(0));
}

TEST(an_added_premiumize_folder_reads_its_files) {
	Rig rig;
	const std::string key = rig.hub.open_added(
	    Provider::Premiumize,
	    json::parse(R"({"ok":true,"id":"trNew","added":true,"transfers":[{"id":"trNew","name":"Aurora","status":"finished","folder_id":"fAurora","file_id":null}]})").value);
	const Entry *e = rig.hub.find(key);
	CHECK(e != nullptr);
	rig.hub.load_inventory(*e);
	CHECK(rig.hub.inventory(*e).loading);
	rig.settle();
	const Inventory inv = rig.hub.inventory(*rig.hub.find(key));
	CHECK(inv.known);
	CHECK_EQ(inv.files.size(), size_t(4));
	CHECK_EQ(plan_download_all(*e, inv).jobs.size(), size_t(4));
	CHECK_EQ(plan_download_file(*e, inv, 2).jobs.size(), size_t(1));
}

TEST(an_answer_without_an_item_opens_nothing) {
	Rig rig;
	CHECK(rig.hub.open_added(Provider::TorBox, json::parse(R"({"ok":true,"id":"5005","added":true})").value).empty());
	CHECK(rig.hub.open_added(Provider::RealDebrid, json::parse(R"({"ok":true,"id":"rd1","added":true})").value).empty());
	CHECK(rig.hub.find("torbox:torrents:5005") == nullptr);
}

TEST(an_added_result_goes_with_the_sign_in) {
	Rig rig;
	const std::string key = rig.hub.open_added(Provider::TorBox, json::parse(kAddedTorrent).value);
	rig.sign_out(Provider::TorBox);
	CHECK(rig.hub.find(key) == nullptr);
}

TEST(the_library_looks_again_after_something_was_added) {
	Rig rig;
	int64_t now = 1000000;
	rig.hub.set_clock([&now] { return now; });
	rig.hub.ensure(Provider::TorBox);
	rig.settle();
	LibraryHub::Screen screen;
	screen.on[static_cast<size_t>(Provider::TorBox)] = true;
	rig.hub.keep_fresh(screen);
	rig.hub.left();
	const size_t before = rig.count("list?kind=torrents");
	now += 5000;   // far too soon for a library that is only a few seconds old
	rig.hub.keep_fresh(screen);
	rig.settle();
	CHECK_EQ(rig.count("list?kind=torrents"), before);
	rig.hub.left();
	rig.hub.added(Provider::TorBox);
	rig.hub.keep_fresh(screen);
	rig.settle();
	const size_t after = rig.count("list?kind=torrents");
	CHECK(after > before);
	rig.hub.left();
	now += 5000;
	rig.hub.keep_fresh(screen);   // once is enough
	rig.settle();
	CHECK_EQ(rig.count("list?kind=torrents"), after);
}

TEST(rd_completed_torrents_without_list_links_are_resolved_when_opened) {
	Rig rig;
	rig.service->body("rd/torrents", R"({"total":3,"data":[{"id":"R1","status":"downloaded","filename":"Game"},
		{"id":"R2","status":"downloaded","filename":"Game 2","links":[]},{"id":"R3","status":"error"}]})");
	rig.service->body("rd/downloads", R"({"total":0,"data":[]})");
	rig.service->body("rd/info?id=R1", R"({"id":"R1","filename":"Game","status":"downloaded","paired":true,"files":[{"path":"game.pkg","link":"a"}]})");
	rig.hub.ensure(Provider::RealDebrid);
	rig.settle();
	auto &list = rig.hub.listing(Provider::RealDebrid, false, "", Sort::NameAsc);
	CHECK_EQ(list.rows.size(), size_t(2));
	CHECK_EQ(rig.count("rd/info"), size_t(0));
	const auto *e = rig.hub.find("realdebrid:rd-torrents:R1");
	CHECK(e);
	if (!e) return;
	rig.hub.load_inventory(*e);
	rig.settle();
	CHECK(plan_install_file(*e, rig.hub.inventory(*e), 0).ok);
	CHECK_EQ(rig.count("rd/info"), size_t(1));
}

TEST(added_torrents_check_the_exact_id_once_after_three_seconds_and_offer_install) {
	for (auto p : {Provider::RealDebrid, Provider::AllDebrid}) {
		Rig rig;
		int64_t now = 15000;
		rig.hub.set_clock([&] { return now; });
		const auto route = p == Provider::RealDebrid ? "rd/info?id=123" : "ad/info?id=123";
		rig.service->body("search/add", std::string(R"({"ok":true,"added":true,"id":"123","provider":)") + json::quote(provider_id(p)) + "}");
		rig.service->body(route, R"({"ok":true,"id":"123","status":"downloaded","paired":true,"filename":"Game",
			"files":[{"id":"4","path":"Game/game.pkg","bytes":123,"link":"https://example.test/4"}]})");
		std::string key;
		rig.hub.add_result(p, api::search_add(provider_id(p), "abc", "", "Game", false, "add"),
		                   [&](const Reply &r) { key = rig.hub.open_added(p, r.json); });
		rig.settle();
		now += 2999;
		rig.hub.update(rig.snap);
		CHECK_EQ(rig.count(route), size_t(0));
		CHECK(key.empty());
		++now;
		rig.hub.update(rig.snap);
		rig.hub.update(rig.snap);
		rig.settle();
		const Entry *e = rig.hub.find(key);
		CHECK(e && e->provider == p && e->id == "123");
		if (!e) continue;
		rig.hub.load_inventory(*e);
		rig.settle();
		CHECK_EQ(rig.count(route), size_t(1));
		CHECK_EQ(rig.count("search/add"), size_t(1));
		auto inv = rig.hub.inventory(*e);
		CHECK(library_actions(*e, inv).front().what == ActSpec::What::Install);
		auto plan = plan_install_file(*e, inv, 0);
		CHECK(plan.ok && plan.installs[0].url == "https://example.test/4");
		CHECK_EQ(rig.count("install"), size_t(0));
	}
}

TEST(a_late_or_unusable_check_does_not_open_another_torrent_or_repeat_the_add) {
	for (int scenario = 0; scenario < 5; ++scenario) {
		Rig rig;
		rig.service->body("search/add", R"({"ok":true,"added":true,"provider":"realdebrid","id":"RD1"})");
		if (scenario == 0) rig.service->fail("rd/info", "Unavailable");
		else if (scenario == 1) rig.service->body("rd/info", R"({"id":"RD1","status":"downloading"})");
		else if (scenario == 2) rig.service->body("rd/info", R"({"id":"RD2","status":"downloaded","links":["l"]})");
		else rig.service->body("rd/info", R"({"id":"RD1","status":"downloaded","paired":true,"files":[]})");
		bool answered = false;
		rig.hub.add_result(Provider::RealDebrid, api::search_add("realdebrid", "abc", "", "Game", false, "add"),
		                   [&](const Reply &r) {
			answered = true;
			CHECK(r.ok);
			CHECK(rig.hub.open_added(Provider::RealDebrid, r.json).empty());
		});
		rig.settle(2);
		if (scenario == 4) rig.sign_out(Provider::RealDebrid);
		rig.settle(7);
		rig.hub.update(rig.snap);
		rig.settle();
		CHECK(answered);
		CHECK_EQ(rig.count("search/add"), size_t(1));
		CHECK_EQ(rig.count("rd/info"), size_t(scenario == 4 ? 0 : 1));
	}
}

TEST_MAIN()
