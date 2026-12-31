#include "browse_store.hpp"
#include "check.hpp"
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <csignal>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace dm;
using namespace dm::browse;

static std::string source() {
	std::string s = "\xef\xbb\xbfplatform,igdb_title,igdb_id,info_hash,magnet_uri,rutracker_title,igdb_description,igdb_genres,torbox_cached,premiumize_cached,igdb_release_year\r\n";
	for (int i = 0; i < 4; ++i) {
		std::string hash(40, 'a' + i);
		s += std::string(i == 3 ? "PS4," : "PS5,") + (i == 2 ? "Beach,2," : "Aurora,1,") + hash +
		     ",magnet:?xt=urn:btih:" + hash + "&tr=abc,Edition " + std::to_string(i) +
		     ",\"A, \"\"quoted\"\"\r\nstory\"," + (i == 2 ? "Sport" : "Adventure; Action") + ",1,1," + (i == 2 ? "2025" : "2021") + "\r\n";
	}
	return s;
}

TEST(catalog_defaults_to_ps5_and_feed_verdicts_are_ignored) {
	auto csv = source();
	auto rows = browse::parse(csv);
	CHECK_EQ(rows.size(), size_t(4));
	CHECK(default_platform == Platform::PS5);
	CHECK_EQ(platforms.size(), size_t(6));
	if (rows.size() != 4) return;
	CHECK_EQ(rows[0].description, "A, \"quoted\"\r\nstory");
	CHECK_EQ(rows[0].cached | rows[0].checked, 0);
	CHECK_EQ(filter(rows, default_platform, 0, "", "", Sort::Name).size(), size_t(2));
	CHECK(filter(rows, default_platform, 3, "", "", Sort::Name).empty());
	CHECK(browse::parse(csv + "PS5,\"truncated").empty());
	CHECK(browse::parse("<html>error</html>").empty());
	CHECK(cover_id("https://images.igdb.com/igdb/image/upload/t_cover_big_2x/co123.jpg") == "co123");
	CHECK(cover_id("https://example.org/co123.jpg").empty());
	csv.replace(csv.find("btih:") + 5, 1, "b");
	CHECK_EQ(browse::parse(csv).size(), size_t(3));
}

TEST(platform_tabs_keep_ports_of_the_same_game_and_their_cache_verdicts_separate) {
	auto csv = source();
	const auto row = csv.substr(csv.find("PS4,"));
	for (const std::string platform : {"PS3", "PS2", "PS1", "PS4"}) {
		auto copy = row;
		copy.replace(0, 3, platform);
		csv += copy;
	}
	auto rows = browse::parse(csv);
	CHECK_EQ(rows.size(), size_t(6)); // PS1 and the duplicate PS4 release are ignored
	if (rows.size() != 6) return;
	CHECK(apply_batch(rows, torbox, 0, 6, json::parse("[null,null,null,[],null,null]").value));
	CHECK(apply_batch(rows, premiumize, 0, 6, json::parse("[null,null,null,null,[],null]").value));
	for (const auto platform : {Platform::PS5, Platform::PS4, Platform::PS3, Platform::PS2}) {
		const auto games = filter(rows, platform, 0, "Aurora", "Action", Sort::Name);
		CHECK_EQ(games.size(), size_t(1));
		if (games.empty()) continue;
		CHECK_EQ(games.front().releases.size(), platform == Platform::PS5 ? size_t(2) : size_t(1));
		for (auto i : games.front().releases) CHECK(rows[i].platform == platform);
		CHECK_EQ(games.front().cached, platform == Platform::PS4 ? torbox : platform == Platform::PS3 ? premiumize : 0);
		CHECK_EQ(filter(rows, platform, torbox, "", "", Sort::Newest).size(), platform == Platform::PS4 ? size_t(1) : size_t(0));
		CHECK_EQ(filter(rows, platform, premiumize, "", "", Sort::Rating).size(), platform == Platform::PS3 ? size_t(1) : size_t(0));
		const auto info = platform_info(rows, platform);
		CHECK_EQ(info.releases, platform == Platform::PS5 ? size_t(3) : size_t(1));
		CHECK_EQ(info.genres.size(), platform == Platform::PS5 ? size_t(3) : size_t(2));
	}
	CHECK_EQ(std::string(label(rows[4].platform)), "PS3");
	CHECK_EQ(std::string(label(rows[5].platform)), "PS2");
}

TEST(vr_tags_are_exact_and_share_the_console_release) {
	auto csv = source();
	csv.replace(csv.find("platform,"), 9, "platform,platforms,");
	size_t at = csv.find('\n') + 1;
	for (const std::string tags : {"PS5; PSVR2", "PS5; PSVR; PSVR2", "PS5", "PS4; PSVR"}) {
		csv.insert(at + 4, tags + ",");
		at = csv.find("\r\nPS", at) + 2;
	}
	auto rows = browse::parse(csv);
	CHECK_EQ(rows.size(), size_t(4));
	if (rows.size() != 4) return;
	CHECK(rows[0].on(Platform::PS5) && rows[0].on(Platform::PSVR2) && !rows[0].on(Platform::PSVR));
	CHECK(rows[1].on(Platform::PSVR) && rows[1].on(Platform::PSVR2));
	CHECK(rows[3].on(Platform::PSVR) && !rows[3].on(Platform::PSVR2));
	CHECK(apply_batch(rows, torbox, 0, 4, json::parse("[[],null,null,null]").value));
	CHECK_EQ(filter(rows, Platform::PSVR2, torbox, "", "", Sort::Name).size(), size_t(1));
	CHECK(filter(rows, Platform::PSVR, torbox, "", "", Sort::Name).empty());
	CHECK_EQ(platform_info(rows, Platform::PSVR).releases, size_t(2));
	CHECK_EQ(platform_info(rows, Platform::PSVR2).releases, size_t(2));
}

TEST(gfs_links_follow_connected_accounts_without_polluting_torrent_cache) {
	const std::string csv =
	    "platform,title,title_id,package_key,link_id,download_url,raw_hostname,link_name,catalog,version,supports_torbox,supports_premiumize,supports_real_debrid,supports_all_debrid\n"
	    "PS5,Aurora,PPSA12345,p1,1,https://gofile.io/d/demo,gofile.io,Base,pfs,1.0,1,1,0,0\n"
	    "PS5,Aurora,PPSA12345,p1,2,https://www.mediafire.com/demo,mediafire.com,Update,pfs,1.1,1,1,1,1\n"
	    "PSVR2,Aurora,PPSA12345,p2,3,https://archive.org/demo,archive.org,Part 1,psvr2,1.0,1,0,0,0\n"
	    "PSVR2,Aurora,PPSA12345,p2,4,https://archive.org/demo2,archive.org,Part 2,psvr2,1.0,1,0,0,0\n"
	    "PS5,Other,PPSA12346,p3,5,https://archive.org/x,archive.org,No,fpkg,1,0,0,0,0\n"
	    "PS5,Other,PPSA12346,p3,6,https://mega.nz/file/invalid,mega.nz,No,fpkg,1,1,1,1,1\n"
	    "PS5,Other,PPSA12346,p3,7,https://example.com/x,mediafire.com,No,fpkg,1,1,1,1,1\n";
	auto links = parse_gfs(csv);
	CHECK_EQ(links.size(), size_t(4));
	if (links.size() != 4) return;
	CHECK(links[0].queued(lib::Provider::Premiumize));
	CHECK(!links[1].queued(lib::Provider::Premiumize));
	CHECK(links[1].queued(lib::Provider::TorBox));
	CHECK(!links[1].queued(lib::Provider::RealDebrid));
	CHECK(!links[1].queued(lib::Provider::AllDebrid));
	CHECK(!host_link("https://gofile.io@other.example/path", "gofile.io"));
	CHECK(!host_link("http://gofile.io/path", "gofile.io"));
	CHECK(parse_gfs(csv + "PSVR,\"broken").empty());
	CHECK(filter(links, Platform::PS5, 0, "", "", Sort::Name).empty());
	CHECK(filter(links, Platform::PSVR2, 0, "", "", Sort::Name, real_debrid).empty());
	const auto vr = filter(links, Platform::PSVR2, gfs_only, "", "", Sort::Name, torbox);
	CHECK_EQ(vr.size(), size_t(1));
	if (!vr.empty()) CHECK_EQ(vr[0].releases.size(), size_t(2));
	auto rows = browse::parse(source());
	append_gfs(rows, std::move(links));
	CHECK_EQ(rows[4].id, rows[0].id);
	CHECK_EQ(rows[4].description, rows[0].description);
	CHECK(rows[4].hash.empty());
	CHECK(!apply_batch(rows, torbox, 3, 2, json::parse("[[],[]]").value));
	CHECK_EQ(rows[3].checked, 0);
	CHECK(filter(rows, Platform::PS5, torbox, "", "", Sort::Name, torbox).empty());
	auto rd = filter(rows, Platform::PS5, gfs_only | real_debrid, "update", "", Sort::Name, 15);
	CHECK_EQ(rd.size(), size_t(1));
	if (rd.size() == 1) {
		CHECK(rd[0].releases == std::vector<size_t>{5});
		CHECK_EQ(rd[0].supported, real_debrid);
	}
	CHECK_EQ(filter(rows, Platform::PS5, torrents_only, "", "", Sort::Name, 15).size(), size_t(2));
}

// A GFS row for PS5 with the optional details: the IGDB export's own column names.
static std::string gfs_with_details(const std::vector<std::array<std::string, 3>> &rows) { // title, IGDB ID, the other details
	std::string s = "platform,title,title_id,package_key,link_id,download_url,raw_hostname,supports_torbox,supports_premiumize,supports_real_debrid,supports_all_debrid,poster_url,"
	                "igdb_id,igdb_title,igdb_description,igdb_genres,igdb_developers,igdb_publishers,igdb_game_modes,igdb_release_date,igdb_release_year,igdb_rating,igdb_poster_url\n";
	int n = 0;
	for (const auto &[title, id, details] : rows) {
		const auto i = std::to_string(++n);
		s += "PS5," + title + ",PPSA0000" + i + ",p" + i + "," + i + ",https://gofile.io/d/" + i +
		     ",gofile.io,1,1,1,1,https://image.api.playstation.com/" + i + ".png," + id + "," + details + "\n";
	}
	return s;
}

TEST(a_gfs_game_shows_its_own_igdb_details) {
	Catalog rows; // the IGDB export does not list it: it has no torrent
	append_gfs(rows, parse_gfs(gfs_with_details({
	    {"FarCry 6", "55", "Far Cry 6,\"Dani, a guerrilla\",Shooter; Adventure,Ubisoft Toronto,Ubisoft,Co-operative,2021-10-07,2021,74.6,https://images.igdb.com/igdb/image/upload/t_cover_big_2x/co2npp.jpg"},
	    {"Unknown", "", ",,,,,,,,,"}})));
	CHECK_EQ(rows.size(), size_t(2));
	if (rows.size() != 2) return;
	const auto &r = rows[0];
	CHECK_EQ(r.title, "FarCry 6");
	CHECK_EQ(r.id, "55");
	CHECK_EQ(r.description, "Dani, a guerrilla");
	CHECK_EQ(r.studio, "Ubisoft Toronto");
	CHECK_EQ(r.publisher, "Ubisoft");
	CHECK_EQ(r.modes, "Co-operative");
	CHECK_EQ(r.date, "2021-10-07");
	CHECK_EQ(r.year, "2021");
	CHECK_EQ(r.rating, 75);
	CHECK_EQ(r.cover, "co2npp");
	CHECK_EQ(rows[1].cover, "https://image.api.playstation.com/2.png"); // without an IGDB cover the feed's poster stays
	CHECK_EQ(filter(rows, Platform::PS5, 0, "", "Adventure", Sort::Name, 15).size(), size_t(1));
	for (const auto *query : {"far cry", "farcry", "ubisoft toronto", "2021"})
		CHECK_EQ(filter(rows, Platform::PS5, 0, query, "", Sort::Name, 15).size(), size_t(1));
}

TEST(a_gfs_igdb_id_joins_the_game_whatever_the_title_says) {
	auto rows = browse::parse(source());
	append_gfs(rows, parse_gfs(gfs_with_details({
	    {"Aurora - Deluxe", "1", ",,,,,,,,,"},
	    {"Beach", "1", ",Its own story,,,,,,,,"}}))); // the ID counts, not the title of game 2
	CHECK_EQ(rows.size(), size_t(6));
	if (rows.size() != 6) return;
	CHECK_EQ(rows[4].description, rows[0].description);
	CHECK_EQ(rows[4].genres, rows[0].genres);
	CHECK_EQ(rows[4].year, rows[0].year);
	CHECK_EQ(rows[5].description, "Its own story");
	CHECK_EQ(rows[5].genres, rows[0].genres);
	const auto games = filter(rows, Platform::PS5, 0, "", "", Sort::Name, 15);
	CHECK_EQ(games.size(), size_t(2));
	if (!games.empty()) CHECK(games[0].releases == (std::vector<size_t>{0, 1, 4, 5}));
}

TEST(a_gfs_id_that_is_not_an_igdb_id_never_joins_games) {
	Catalog rows;
	append_gfs(rows, parse_gfs(gfs_with_details({
	    {"One", "0", ",First,,,,,,,,"}, {"Two", "0", ",Second,,,,,,,,"}, {"Three", "null", ",,,,,,,,,"}, {"Four", "null", ",,,,,,,,,"}})));
	CHECK_EQ(filter(rows, Platform::PS5, 0, "", "", Sort::Name, 15).size(), size_t(4));
	if (rows.size() == 4) CHECK_EQ(rows[1].description, "Second"); // details from another source than IGDB still show
}

TEST(multipart_gfs_release_preserves_the_alias_order_and_separate_mirror) {
	const std::string header = "platform,title,title_id,package_key,link_id,link_name,raw_hostname,download_url,download_urls,part_count,is_multipart,hoster_key,hoster_domains,supports_torbox,supports_premiumize,supports_real_debrid,supports_all_debrid\n";
	const std::string base = "PSVR2,Example,PPSA12345,same,";
	const std::string host = ",vikingfile,vik1ngfile.site; vikingfile.com,1,0,0,0\n";
	const std::string one = "https://vikingfile.com/f/part1", two = "https://vik1ngfile.site/f/part2";
	const std::string mirror = base + R"(11,Viki mirror,vik1ngfile.site,https://vik1ngfile.site/f/mirror,"[""https://vik1ngfile.site/f/mirror""]",1,0)" + host;
	const auto csv = header + base + R"(10,Viki,vikingfile.com,https://vikingfile.com/f/part1,"[""https://vikingfile.com/f/part1"",""https://vik1ngfile.site/f/part2""]",2,1)" + host + mirror;
	const auto rows = parse_gfs(csv);
	CHECK_EQ(rows.size(), size_t(2));
	if (rows.size() != 2) return;
	CHECK(rows[0].links == (std::vector<std::string>{one, two}));
	CHECK(rows[0].key(0) != rows[0].key(1));
	CHECK_EQ(rows[1].links.size(), size_t(1));
	const auto games = filter(rows, Platform::PSVR2, gfs_only, "", "", Sort::Name, torbox);
	CHECK_EQ(games.size(), size_t(1));
	if (!games.empty()) CHECK_EQ(games.front().releases.size(), size_t(2));
	const auto legacy = header +
	    base + "12,Viki pt.2,vik1ngfile.site," + two + ",,1,0" + host +
	    mirror + base + "10,Viki pt.1,vikingfile.com," + one + ",,1,0" + host;
	auto grouped = parse_gfs(legacy);
	CHECK_EQ(grouped.size(), size_t(2));
	if (grouped.size() == 2) {
		CHECK_EQ(grouped.back().name, "Viki");
		CHECK(grouped.back().links == rows[0].links);
	}
	for (const auto &replace : {std::pair{"2,1,vikingfile", "3,1,vikingfile"},
	                           std::pair{"vik1ngfile.site/f/part2", "other.invalid/f/part2"},
	                           std::pair{"vik1ngfile.site/f/part2", "vikingfile.com/f/part1"}}) {
		auto broken = csv;
		broken.replace(broken.find(replace.first), std::string(replace.first).size(), replace.second);
		const auto parsed = parse_gfs(broken);
		CHECK_EQ(parsed.size(), size_t(1));
		if (!parsed.empty()) CHECK_EQ(parsed[0].name, "Viki mirror");
	}
}

TEST(mega_uses_the_exported_support_flag_and_requires_a_key) {
	const std::string header = "platform,title,title_id,package_key,link_id,link_name,raw_hostname,download_url,supports_torbox,supports_premiumize,supports_real_debrid,supports_all_debrid\n";
	for (const std::string flag : {"0", "1"}) {
		auto rows = parse_gfs(header + "PSVR,Example,CUSA12345,one,1,Mega,mega.nz,https://mega.nz/file/demo#key,1,1,1," + flag + "\n"
		                              "PSVR,Example,CUSA12345,one,2,Mega,mega.nz,https://mega.nz/file/missing,1,1,1,1\n");
		CHECK_EQ(rows.size(), size_t(1));
		CHECK_EQ(filter(rows, Platform::PSVR, gfs_only, "", "", Sort::Name, all_debrid).size(), size_t(flag == "1"));
	}
}

TEST(web_download_rechecks_the_existing_id_and_processing_is_not_ready) {
	WebDownload web{"105"};
	CHECK(web.due(0));
	web.begin();
	CHECK(!web.due(5000));
	web.finish(1000, true);
	CHECK(!web.due(3999));
	CHECK(web.due(4000));
	web.begin();
	web.finish(4300, true);
	CHECK(!web.due(12299));
	CHECK(web.due(12300));
	web.begin();
	web.finish(13000, true);
	CHECK(!web.due(90000));
	CHECK_EQ(api::web_status(web.id).path, "browse/web-status");
	CHECK_EQ(encode_form(api::web_status(web.id).form), "id=105");
	CHECK_EQ(api::browse_hoster("torbox", "https://archive.org/demo", true).path, "browse/web-cache");
	CHECK(api::browse_hoster("torbox", "https://archive.org/demo").total_ms > 60000);
	const auto finished = json::parse(R"({"data":{"id":105,"download_finished":true,"download_state":"processing","files":[{"id":2,"name":"file.pkg"}]}})").value;
	CHECK(!lib::hoster_entry(lib::Provider::TorBox, "gfs:105", "Example", "", finished));
	web.opened = true;
	CHECK(!web.due(99000));
}

TEST(hosted_files_use_the_library_install_and_download_plans) {
	using P = lib::Provider;
	const auto direct = json::parse(R"({"content":[{"path":"sample.pkg","size":12345}]})").value;
	const std::string url = "https://1fichier.com/?demo";
	for (P provider : {P::RealDebrid, P::AllDebrid, P::Premiumize}) {
		auto e = lib::hoster_entry(provider, "gfs:1", "Example", url, direct);
		CHECK(e.has_value());
		if (!e) continue;
		auto inv = lib::inventory_of(*e);
		const auto actions = lib::library_actions(*e, inv);
		CHECK(actions[0].what == lib::ActSpec::What::Install);
		const auto plan = lib::plan_install_file(*e, inv, 0);
		CHECK(plan.ok);
		if (!plan.ok) continue;
		const auto &s = plan.installs[0];
		CHECK_EQ(s.kind, provider == P::Premiumize ? "pmgfs" : provider == P::AllDebrid ? "ad" : "rd");
		CHECK_EQ(s.url, url);
		CHECK_EQ(s.name, "sample.pkg");
		CHECK_EQ(lib::plan_download_file(*e, inv, 0).jobs[0].url, url);
	}
	const auto mixed = json::parse(R"({"content":[{"path":"docs.zip","size":4},{"path":"a/patch.pkg","size":7}]})").value;
	auto pm = lib::hoster_entry(P::Premiumize, "gfs:2", "Package", url, mixed);
	CHECK(pm.has_value());
	if (!pm) return;
	auto inv = lib::inventory_of(*pm);
	CHECK(!lib::plan_install_all(*pm, inv).ok);
	CHECK(!lib::plan_install_file(*pm, inv, 0).ok);
	CHECK_EQ(lib::plan_install_file(*pm, inv, 1).installs[0].file_id, "1");
	CHECK_EQ(lib::plan_download_all(*pm, inv).jobs[1].file_id, "1");
	CHECK(!lib::hoster_entry(P::TorBox, "gfs:1", "Game", url, json::parse(R"({"added":true})").value));
	const auto web = json::parse(R"({"data":{"id":157,"download_present":true,"files":[{"id":11,"name":"ready.pkg","size":12}]}})").value;
	auto tb = lib::hoster_entry(P::TorBox, "gfs:1", "Game", url, web);
	CHECK(tb.has_value());
	if (!tb) return;
	auto plan = lib::plan_install_file(*tb, lib::inventory_of(*tb), 0);
	CHECK(plan.ok);
	if (!plan.ok) return;
	CHECK_EQ(plan.installs[0].kind, "webdl");
	CHECK_EQ(plan.installs[0].id, "157");
	CHECK_EQ(plan.installs[0].file_id, "11");
}

TEST(older_saved_ps5_catalog_never_falls_back_to_ps5_on_an_empty_tab) {
	auto csv = source();
	csv.erase(csv.find("PS4,"));
	auto rows = browse::parse(csv);
	CHECK_EQ(platform_info(rows, default_platform).releases, size_t(3));
	CHECK_EQ(platform_info(rows, Platform::PS2).releases, size_t(0));
	CHECK(filter(rows, Platform::PS2, 0, "", "", Sort::Name).empty());
}

TEST(availability_and_files_stay_with_their_own_release_and_account) {
	auto rows = browse::parse(source());
	if (rows.size() != 4) { CHECK(false); return; }
	CHECK(!apply_batch(rows, torbox, 0, 3, json::parse("[[],null]").value));
	CHECK(!apply_batch(rows, premiumize, 0, 3, json::parse("[[],true,null]").value));
	CHECK_EQ(rows[0].checked, 0);
	CHECK(apply_batch(rows, torbox, 0, 3, json::parse(R"([["a.pkg","b.pkg"],null,null])").value));
	CHECK(apply_batch(rows, premiumize, 0, 3, json::parse(R"([["pm.pkg"],[],null])").value));
	CHECK_EQ(rows[0].cached, 3);
	CHECK_EQ(rows[0].files[0].size(), size_t(2));
	CHECK_EQ(rows[0].files[1].size(), size_t(1));
	CHECK_EQ(rows[2].checked, 3);
	CHECK_EQ(rows[2].cached, 0);
	const auto all = filter(rows, default_platform, 0, "", "", Sort::Newest);
	CHECK_EQ(all.front().releases.front(), size_t(2));
	CHECK_EQ(filter(rows, default_platform, torbox, "", "", Sort::Name).front().releases.size(), size_t(1));
	CHECK_EQ(filter(rows, default_platform, premiumize, "aUrOrA", "Action", Sort::Name).front().releases.size(), size_t(2));
	CHECK(filter(rows, default_platform, torbox, "edition 1", "", Sort::Name).empty());
	CHECK_EQ(filter(rows, default_platform, 3, "", "", Sort::Name).size(), size_t(1));
}

TEST(large_cache_batches_keep_release_order_across_the_tail) {
	Catalog rows(1209);
	CHECK_EQ(kCheckBatch, size_t(1000));
	std::string reply = "[";
	for (size_t i = 0; i < rows.size(); ++i) {
		const auto start = i / kCheckBatch * kCheckBatch;
		if (i != start) reply += ",";
		reply += "[\"" + std::to_string(i) + ".pkg\"]";
		if (i + 1 == rows.size() || i + 1 == start + kCheckBatch) {
			auto hits = json::parse(reply + "]").value;
			CHECK(!apply_batch(rows, premiumize, start, i - start, hits));
			CHECK(apply_batch(rows, torbox, start, i - start + 1, hits));
			reply = "[";
		}
	}
	for (size_t i = 0; i < rows.size(); ++i) {
		CHECK_EQ(rows[i].checked, torbox);
		CHECK_EQ(rows[i].cached, torbox);
		CHECK(rows[i].files[0] == std::vector<std::string>{std::to_string(i) + ".pkg"});
		CHECK(rows[i].files[1].empty());
	}
}

TEST(cache_retry_reduces_the_batch_without_retrying_a_refusal) {
	CacheRetry retry;
	CHECK(retry.schedule(502, 1000));
	CHECK_EQ(retry.limit, size_t(500));
	CHECK(retry.schedule(200, 500)); // invalid JSON or wrong answer length
	CHECK_EQ(retry.limit, size_t(250));
	CHECK(!retry.schedule(0, 250));
	CacheRetry tail;
	CHECK(tail.schedule(0, 83));
	CHECK_EQ(std::min(tail.limit, size_t(83)), size_t(83));
	for (int status : {401, 403, 404, 429}) CHECK(!CacheRetry().schedule(status, 1000));
	CacheRetry legacy;
	CHECK(legacy.schedule(400, 1000));
	CHECK_EQ(legacy.limit, size_t(100));
	CHECK(!legacy.schedule(400, 100));
}

TEST(browse_art_uses_a_bounded_playstation_rendition_and_legacy_igdb_ids) {
	const std::string url = "https://image.api.playstation.com/vulcan/ap/rnd/cover.jpg";
	CHECK_EQ(poster_request(url), url + "?w=600&h=900");
	CHECK_EQ(poster_request(url + "?x=1"), url + "?x=1");
	CHECK_EQ(poster_request("https://image.api.playstation.com.example/cover.jpg"), "https://image.api.playstation.com.example/cover.jpg");
	CHECK(cover_dimensions(1440, 2160));
	CHECK(cover_dimensions(1612, 2160));
	CHECK(!cover_dimensions(3000, 3000));
	CHECK(!cover_dimensions(5000, 1));
	CHECK(!cover_dimensions(0, 0));
	const std::string root = "https://images.igdb.com/igdb/image/upload/t_cover_big_2x/";
	CHECK_EQ(cover_id(root + "ttefts3zgtz3obn9arzh.jpg"), "ttefts3zgtz3obn9arzh");
	CHECK(cover_id(root + "not-an-id.jpg").empty());
	CHECK(cover_id(root + "ttefts3zgtz3obn9ar?h.jpg").empty());
}

// A service on 127.0.0.1 that gives every request the same answer.
class FixedAnswer {
public:
	FixedAnswer(const std::string &status, const std::string &body, size_t announced = 0)
	    : answer_("HTTP/1.1 " + status + "\r\nContent-Length: " + std::to_string(announced ? announced : body.size()) +
	              "\r\nConnection: close\r\n\r\n" + body) {
		signal(SIGPIPE, SIG_IGN); // the title hangs up on an answer it does not want
		fd_ = socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		bind(fd_, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
		socklen_t len = sizeof addr;
		getsockname(fd_, reinterpret_cast<sockaddr *>(&addr), &len);
		port_ = ntohs(addr.sin_port);
		listen(fd_, 4);
		thread_ = std::thread([this] { run(); });
	}
	~FixedAnswer() {
		stop_ = true;
		thread_.join();
		close(fd_);
	}
	int port() const { return port_; }

private:
	void run() {
		while (!stop_) {
			pollfd p{fd_, POLLIN, 0};
			if (poll(&p, 1, 20) <= 0) continue;
			const int client = accept(fd_, nullptr, nullptr);
			if (client < 0) continue;
			std::string request;
			char buf[4096];
			while (request.find("\r\n\r\n") == request.npos) {
				const auto n = recv(client, buf, sizeof buf, 0);
				if (n <= 0) break;
				request.append(buf, size_t(n));
			}
			for (size_t at = 0; at < answer_.size();) {
				const auto n = send(client, answer_.data() + at, answer_.size() - at, 0);
				if (n <= 0) break;
				at += size_t(n);
			}
			close(client);
		}
	}
	std::string answer_;
	int fd_ = -1, port_ = 0;
	std::atomic<bool> stop_{false};
	std::thread thread_;
};

struct FeedDir {
	std::string path = std::string(std::getenv("DM_TMP")) + "/feed-" + std::to_string(getpid());
	~FeedDir() {
		unlink((path + "/igdb.csv").c_str());
		unlink((path + "/gfs.csv").c_str());
		rmdir(path.c_str());
	}
};

// The live catalog passed 16 MiB in December 2026: Browse then lost every IGDB game.
TEST(a_catalog_over_16_mib_loads_and_its_saved_copy_loads_again) {
	std::string csv = "platform,igdb_title,igdb_id,info_hash,magnet_uri,rutracker_title,igdb_description\r\n";
	const std::string story(62000, 's');
	for (int i = 0; i < 300; ++i) {
		const auto id = std::to_string(1000 + i);
		const auto hash = std::string(36, 'a') + id;
		csv += "PS5,Game " + id + "," + id + "," + hash + ",magnet:?xt=urn:btih:" + hash + ",Edition," + story + "\r\n";
	}
	CHECK(csv.size() > (17u << 20));
	FeedDir dir;
	std::string error;
	{
		FixedAnswer service("200 OK", csv);
		CHECK_EQ(load_feed(dir.path, service.port(), true, false, error).size(), size_t(300));
		CHECK_EQ(error, std::string());
	}
	CHECK_EQ(load_feed(dir.path, 0, false, false, error).size(), size_t(300));
}

TEST(a_catalog_that_is_too_large_says_so_and_keeps_the_saved_copy) {
	FeedDir dir;
	CHECK(write_file_atomic(dir.path + "/igdb.csv", source(), false).empty());
	{
		FixedAnswer service("413 Payload Too Large", "{\"ok\":false,\"error\":\"Catalog too large\"}");
		std::string igdb, gfs;
		CHECK_EQ(load_feed(dir.path, service.port(), true, false, igdb).size(), size_t(4));
		CHECK_EQ(igdb, std::string("The IGDB catalog is too large."));
		load_feed(dir.path, service.port(), true, true, gfs);
		CHECK_EQ(gfs, std::string("The GFS catalog is too large."));
	}
	{
		FixedAnswer service("200 OK", "", 64u << 20); // more than the title itself takes
		std::string igdb;
		CHECK_EQ(load_feed(dir.path, service.port(), true, false, igdb).size(), size_t(4));
		CHECK_EQ(igdb, std::string("The IGDB catalog is too large."));
	}
	{
		FixedAnswer service("502 Bad Gateway", "{\"ok\":false,\"error\":\"Catalog unavailable\"}");
		std::string igdb;
		CHECK_EQ(load_feed(dir.path, service.port(), true, false, igdb).size(), size_t(4));
		CHECK_EQ(igdb, std::string("IGDB refresh failed."));
	}
}

TEST(poster_scan_preserves_saved_art_and_ignores_duplicate_and_missing_ids) {
	const auto dir = std::string(std::getenv("DM_TMP")) + "/covers-" + std::to_string(getpid());
	Catalog rows(5);
	rows[0].cover = rows[1].cover = "coA";
	rows[2].cover = "coB";
	rows[3].cover = "coC";
	CHECK(write_file_atomic(poster_path(dir, "coA"), "saved", false).empty());
	CHECK(write_file_atomic(poster_path(dir, "coB") + ".tmp", "partial", false).empty());
	CHECK(missing_posters(rows, dir) == (std::set<std::string>{"coB", "coC"}));
	CHECK(write_file_atomic(poster_path(dir, "coB"), "complete", false).empty());
	CHECK(missing_posters(rows, dir) == (std::set<std::string>{"coC"}));
	std::string bytes;
	CHECK(read_whole_file(poster_path(dir, "coA"), bytes) && bytes == "saved");
	unlink(poster_path(dir, "coA").c_str());
	unlink(poster_path(dir, "coB").c_str());
	rmdir((dir + "/covers").c_str());
	rmdir(dir.c_str());
}

TEST(background_posters_prioritize_visible_then_finish_the_catalog_across_a_refresh) {
	using namespace std::chrono;
	Posters posters;
	std::atomic<int> calls{0}, focused{0}, visible{0};
	std::promise<void> release;
	auto gate = release.get_future().share();
	auto fetch = [&](std::string id) {
		++calls;
		if (id == "coZ") ++focused;
		if (id == "coY") ++visible;
		gate.wait();
		return id != "coX";
	};
	auto priority = [](const auto &eligible) -> std::string {
		for (auto id : {"coZ", "coY"})
			if (eligible(id)) return id;
		return {};
	};
	const std::set<std::string> ids{"coA", "coX", "coY", "coZ"};
	posters.reset(ids);
	posters.step(false, priority, fetch);
	CHECK_EQ(calls.load(), 0);
	posters.step(true, priority, fetch);
	posters.reset(ids);
	posters.step(true, priority, fetch);
	const auto until = steady_clock::now() + seconds(3);
	while (calls < 2 && steady_clock::now() < until) std::this_thread::yield();
	CHECK_EQ(calls.load(), 2);
	CHECK_EQ(focused.load(), 1);
	CHECK_EQ(visible.load(), 1);
	release.set_value();
	while (posters.remaining() && steady_clock::now() < until) {
		posters.step(true, [](const auto &) { return std::string(); }, fetch);
		std::this_thread::sleep_for(milliseconds(1));
	}
	CHECK_EQ(calls.load(), 4);
	CHECK_EQ(posters.remaining(), size_t(0));
	CHECK_EQ(posters.failed(), size_t(1));
	posters.reset({});
	posters.step(true, priority, fetch);
	CHECK_EQ(calls.load(), 4);
}

TEST_MAIN()
