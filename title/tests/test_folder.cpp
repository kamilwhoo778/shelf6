// The folder picker's model: reading GET dirs, drive and breadcrumb wording, the walk up from a folder that is gone,
// entering, going up, making a folder, and answers that arrive after the picker closed.
#include "check.hpp"
#include "fixture_service.hpp"
#include "folder_browser.hpp"

#include <cstdlib>

using namespace dm;

namespace {

struct Rig {
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(Snapshot());
	ResultRouter router{*source};
	FolderBrowser browser{router};
	std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(std::getenv("DM_FIXTURES") ? std::getenv("DM_FIXTURES") : ".");
	Rig() {
		auto svc = service;
		source->respond([svc](const Request &r) { return (*svc)(r); });
	}
	void run(double seconds, double dt = 0.05) {
		for (double t = 0; t < seconds; t += dt) {
			source->tick(dt);
			router.pump();
		}
	}
	std::vector<std::string> dir_requests() const {
		std::vector<std::string> out;
		for (const Request &r : service->requests)
			if (r.path.compare(0, 4, "dirs") == 0)
				out.push_back(r.path);
		return out;
	}
};

} // namespace

TEST(a_directory_answer_is_read) {
	const json::Value doc = json::parse(R"({"ok":true,"roots":["/data","/mnt/usb0"],"path":"/data/a","parent":"/data","free":1000,"dirs":["x","y"],"files":[{"name":"f.txt","size":12}]})").value;
	const DirListing d = parse_dirs(doc);
	CHECK(d.ok);
	CHECK_EQ(d.path, "/data/a");
	CHECK_EQ(d.parent, "/data");
	CHECK_EQ(d.free, static_cast<int64_t>(1000));
	CHECK_EQ(d.roots.size(), static_cast<size_t>(2));
	CHECK_EQ(d.dirs.size(), static_cast<size_t>(2));
	CHECK_EQ(d.files.size(), static_cast<size_t>(1));
	CHECK_EQ(d.files[0].size, static_cast<int64_t>(12));
	// a top folder has a null parent; roots without a path are not a listing
	CHECK_EQ(parse_dirs(json::parse(R"({"ok":true,"path":"/data","parent":null,"dirs":[]})").value).parent, "");
	CHECK(!parse_dirs(json::parse(R"({"ok":true,"roots":["/data"]})").value).ok);
	CHECK(!parse_dirs(json::parse("[]").value).ok);
	CHECK_EQ(parse_dirs(json::parse(R"({"ok":true,"path":"/data","parent":null,"dirs":[]})").value).free, static_cast<int64_t>(-1));
}

TEST(drives_and_breadcrumbs_have_plain_names) {
	CHECK_EQ(root_label("/data"), "Internal storage");
	CHECK_EQ(root_label("/mnt/usb0"), "USB 0");
	CHECK_EQ(root_label("/mnt/ext2"), "Extended drive 2");
	CHECK_EQ(root_label("/tmp"), "/tmp");
	const std::vector<std::string> roots{"/data", "/mnt/usb0"};
	std::vector<Crumb> c = breadcrumbs("/data/debrid-manager/downloads", roots);
	CHECK_EQ(c.size(), static_cast<size_t>(3));
	CHECK_EQ(c[0].label, "Internal storage");
	CHECK_EQ(c[0].path, "/data");
	CHECK_EQ(c[1].label, "debrid-manager");
	CHECK_EQ(c[1].path, "/data/debrid-manager");
	CHECK_EQ(c[2].path, "/data/debrid-manager/downloads");
	c = breadcrumbs("/mnt/usb0", roots);
	CHECK_EQ(c.size(), static_cast<size_t>(1));
	CHECK_EQ(c[0].label, "USB 0");
	c = breadcrumbs("/mnt/usb0/PS5/Games/", roots);
	CHECK_EQ(c.size(), static_cast<size_t>(3));
	CHECK_EQ(c[2].path, "/mnt/usb0/PS5/Games");
	// a path under no known drive starts at its first folder
	c = breadcrumbs("/tmp/x/y", {});
	CHECK_EQ(c.size(), static_cast<size_t>(3));
	CHECK_EQ(c[0].path, "/tmp");
	CHECK(breadcrumbs("", roots).empty());
	// a root that is only a prefix of another name is not the drive: /mnt/usb1 is not under /mnt/usb
	c = breadcrumbs("/mnt/usb10/a", {"/mnt/usb1", "/mnt/usb10"});
	CHECK_EQ(c[0].path, "/mnt/usb10");
}

TEST(paths_and_folder_names) {
	CHECK_EQ(join_path("/data", "a"), "/data/a");
	CHECK_EQ(join_path("/data/", "a"), "/data/a");
	CHECK_EQ(join_path("/", "a"), "/a");
	CHECK_EQ(parent_of("/data/a/b"), "/data/a");
	CHECK_EQ(parent_of("/data/a/b/"), "/data/a");
	CHECK_EQ(parent_of("/data"), "");
	CHECK_EQ(parent_of("/"), "");
	CHECK_EQ(parent_of(""), "");
	CHECK_EQ(clean_folder_name("Silent Lantern"), "Silent Lantern");
	CHECK_EQ(clean_folder_name("  Games  "), "Games");
	CHECK_EQ(clean_folder_name("a/b\\c"), "a_b_c");     // as the web page: slashes become underscores
	CHECK_EQ(clean_folder_name(""), "");
	CHECK_EQ(clean_folder_name("   "), "");
	CHECK_EQ(clean_folder_name("."), "");
	CHECK_EQ(clean_folder_name(".."), "");
	CHECK_EQ(clean_folder_name("../.."), ".._..");        // no way out of the folder: the slashes are gone
}

TEST(opening_shows_the_folder_and_the_drives) {
	Rig r;
	CHECK(!r.browser.opened());
	r.browser.open("/data/debrid-manager/downloads");
	CHECK(r.browser.opened());
	CHECK(r.browser.loading());
	r.run(0.2);
	CHECK(!r.browser.loading());
	CHECK_EQ(r.browser.path(), "/data/debrid-manager/downloads");
	CHECK_EQ(r.browser.listing().dirs.size(), static_cast<size_t>(4));
	CHECK_EQ(r.browser.listing().dirs[0], "Games");
	CHECK(r.browser.can_go_up());
	CHECK_EQ(r.browser.roots().size(), static_cast<size_t>(3));
	CHECK_EQ(r.browser.message(), "");
	CHECK_EQ(r.dir_requests().size(), static_cast<size_t>(1));
	CHECK_EQ(r.dir_requests()[0], "dirs?path=%2Fdata%2Fdebrid-manager%2Fdownloads");
}

TEST(a_folder_that_is_gone_walks_up_to_the_nearest_that_exists) {
	Rig r;
	r.browser.open("/data/debrid-manager/downloads/Gone/Deeper/");
	r.run(1.0);
	CHECK_EQ(r.browser.path(), "/data/debrid-manager/downloads");
	CHECK_EQ(r.browser.message(), "");   // the walk is quiet
	const std::vector<std::string> asked = r.dir_requests();
	CHECK_EQ(asked.size(), static_cast<size_t>(3));
	CHECK_EQ(asked[0], "dirs?path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FGone%2FDeeper");
	CHECK_EQ(asked[1], "dirs?path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FGone");
}

TEST(nothing_found_ends_at_data_and_an_empty_start_is_data) {
	Rig r;
	r.browser.open("/elsewhere/nothing");
	r.run(1.0);
	CHECK_EQ(r.browser.path(), "/data");
	Rig s;
	s.browser.open("");
	s.run(0.5);
	CHECK_EQ(s.browser.path(), "/data");
	// when even /data fails the reason shows
	Rig t;
	t.service->fail("dirs", "cannot open /data: No such file or directory", 404);
	t.browser.open("/data/x");
	t.run(1.0);
	CHECK_EQ(t.browser.path(), "");
	CHECK_EQ(t.browser.message(), "cannot open /data: No such file or directory");
}

TEST(entering_going_up_and_the_drives) {
	Rig r;
	r.browser.open("/data/debrid-manager");
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/data/debrid-manager");
	r.browser.enter("downloads");
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/data/debrid-manager/downloads");
	r.browser.up();
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/data/debrid-manager");
	r.browser.up();
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/data");
	CHECK(!r.browser.can_go_up());
	r.browser.up();   // nothing above a drive
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/data");
	r.browser.go("/mnt/usb0");
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/mnt/usb0");
	CHECK_EQ(r.browser.listing().free, static_cast<int64_t>(1992294400000));
}

TEST(a_folder_that_cannot_be_opened_keeps_the_old_one_and_says_why) {
	Rig r;
	r.browser.open("/data");
	r.run(0.3);
	r.service->fail("dirs?path=%2Fdata%2Fsandbox", "cannot open /data/sandbox: Permission denied", 404);
	r.browser.enter("sandbox");
	r.run(0.3);
	CHECK_EQ(r.browser.path(), "/data");
	CHECK_EQ(r.browser.message(), "cannot open /data/sandbox: Permission denied");
	r.browser.refresh();
	r.run(0.3);
	CHECK_EQ(r.browser.message(), "");
}

TEST(a_new_folder_is_made_and_entered) {
	Rig r;
	r.browser.open("/data/debrid-manager");
	r.run(0.3);
	r.service->body("dirs?path=%2Fdata%2Fdebrid-manager%2FPS5%20Games", R"({"ok":true,"roots":["/data"],"path":"/data/debrid-manager/PS5 Games","parent":"/data/debrid-manager","free":5,"dirs":[],"files":[]})");
	r.browser.make_folder("  PS5 Games ");
	r.run(0.5);
	bool made = false;
	for (const Request &q : r.service->requests)
		if (q.post && q.path == "mkdir") {
			made = true;
			CHECK_EQ(q.form.size(), static_cast<size_t>(1));
			CHECK_EQ(q.form[0].first, "path");
			CHECK_EQ(q.form[0].second, "/data/debrid-manager/PS5 Games");
		}
	CHECK(made);
	CHECK_EQ(r.browser.path(), "/data/debrid-manager/PS5 Games");
}

TEST(a_new_folder_with_no_name_asks_for_one_and_a_refusal_shows) {
	Rig r;
	r.browser.open("/data");
	r.run(0.3);
	const size_t before = r.service->requests.size();
	r.browser.make_folder("  ");
	CHECK_EQ(r.service->requests.size(), before);
	CHECK_EQ(r.browser.message(), "Type a name for the new folder.");
	r.service->fail("mkdir", "cannot create /data/x: Read-only file system", 500);
	r.browser.make_folder("x");
	r.run(0.3);
	CHECK_EQ(r.browser.message(), "cannot create /data/x: Read-only file system");
	CHECK_EQ(r.browser.path(), "/data");
}

TEST(answers_after_closing_are_ignored) {
	Rig r;
	r.service->slow("dirs", 1.0);
	r.browser.open("/data");
	r.run(0.2);
	r.browser.close();
	r.run(2.0);
	CHECK(!r.browser.opened());
	CHECK_EQ(r.browser.path(), "");
	CHECK(!r.browser.loading());
	// opening again starts clean
	r.browser.open("/data");
	r.run(2.0);
	CHECK_EQ(r.browser.path(), "/data");
}

TEST(each_listing_has_its_own_version) {
	Rig r;
	r.browser.open("/data");
	r.run(0.3);
	const uint32_t v = r.browser.version();
	r.browser.enter("debrid-manager");
	r.run(0.3);
	CHECK(r.browser.version() != v);
}

TEST_MAIN()
