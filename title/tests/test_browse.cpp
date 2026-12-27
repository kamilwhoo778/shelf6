#include "browse_store.hpp"
#include "check.hpp"
#include <atomic>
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

TEST(catalog_is_ps5_only_and_feed_verdicts_are_ignored) {
	auto csv = source();
	auto rows = browse::parse(csv);
	CHECK_EQ(rows.size(), size_t(3));
	if (rows.size() != 3) return;
	CHECK_EQ(rows[0].description, "A, \"quoted\"\r\nstory");
	CHECK_EQ(rows[0].cached | rows[0].checked, 0);
	CHECK_EQ(filter(rows, 0, "", "", Sort::Name).size(), size_t(2));
	CHECK(filter(rows, 3, "", "", Sort::Name).empty());
	CHECK(browse::parse(csv + "PS5,\"truncated").empty());
	CHECK(browse::parse("<html>error</html>").empty());
	CHECK(cover_id("https://images.igdb.com/igdb/image/upload/t_cover_big_2x/co123.jpg") == "co123");
	CHECK(cover_id("https://example.org/co123.jpg").empty());
	csv.replace(csv.find("btih:") + 5, 1, "b");
	CHECK_EQ(browse::parse(csv).size(), size_t(2));
}

TEST(availability_and_files_stay_with_their_own_release_and_account) {
	auto rows = browse::parse(source());
	if (rows.size() != 3) { CHECK(false); return; }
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
	const auto all = filter(rows, 0, "", "", Sort::Newest);
	CHECK_EQ(all.front().releases.front(), size_t(2));
	CHECK_EQ(filter(rows, torbox, "", "", Sort::Name).front().releases.size(), size_t(1));
	CHECK_EQ(filter(rows, premiumize, "aUrOrA", "Action", Sort::Name).front().releases.size(), size_t(2));
	CHECK(filter(rows, torbox, "edition 1", "", Sort::Name).empty());
	CHECK_EQ(filter(rows, 3, "", "", Sort::Name).size(), size_t(1));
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
