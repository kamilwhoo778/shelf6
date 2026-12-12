// The download settings (parse, steppers, writes as the web page sends them, rollback), the service update flow and
// the title updater's placeholder.
#include "check.hpp"
#include "download_settings.hpp"
#include "fixture_service.hpp"
#include "service_update.hpp"
#include "title_update.hpp"

#include <cstdlib>
#include <functional>

using namespace dm;

namespace {

FixedSource::Answer reply(int status, const std::string &body, double delay = 0.0) {
	HttpResponse r;
	r.status = status;
	r.body = body;
	r.connected = true;
	FixedSource::Answer a;
	a.reply = interpret(r);
	a.delay = delay;
	return a;
}

std::string settings_body(bool unpack, bool del, bool auto_remove, int parallel, int connections, int date_order, const char *folder = "/data/debrid-manager/downloads") {
	return std::string("{\"ok\":true,\"folder\":\"") + folder + "\",\"unpack\":" + (unpack ? "true" : "false") + ",\"delete_archives\":" + (del ? "true" : "false") +
	       ",\"auto_remove_completed\":" + (auto_remove ? "true" : "false") + ",\"parallel\":" + std::to_string(parallel) + ",\"connections\":" + std::to_string(connections) +
	       ",\"date_order\":" + std::to_string(date_order) + ",\"free\":442381631488}";
}

// A service that keeps the settings, like the daemon does
struct Rig {
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(Snapshot());
	ResultRouter router{*source};
	SettingsStore store{router};
	bool unpack = true, del = false, auto_remove = false;
	int parallel = 2, connections = 4, date_order = 0;
	std::string folder = "/data/debrid-manager/downloads";
	bool refuse = false;
	std::string refuse_text = "folder not allowed (use /data/... or a USB drive /mnt/usbN/...)";
	double delay = 0.0;
	std::vector<FormFields> posts;
	int gets = 0;

	Rig() {
		source->respond([this](const Request &r) -> std::optional<FixedSource::Answer> {
			if (r.path != "settings")
				return std::nullopt;
			if (!r.post) {
				gets++;
				return reply(200, settings_body(unpack, del, auto_remove, parallel, connections, date_order, folder.c_str()), delay);
			}
			posts.push_back(r.form);
			if (refuse)
				return reply(403, "{\"ok\":false,\"error\":\"" + refuse_text + "\"}", delay);
			for (const auto &f : r.form) {
				if (f.first == "unpack") unpack = f.second == "1";
				if (f.first == "delete") del = f.second == "1";
				if (f.first == "auto_remove_completed") auto_remove = f.second == "1";
				if (f.first == "parallel") parallel = std::atoi(f.second.c_str());
				if (f.first == "connections") connections = std::atoi(f.second.c_str());
				if (f.first == "date_order") date_order = std::atoi(f.second.c_str());
				if (f.first == "folder") folder = f.second;
			}
			return reply(200, settings_body(unpack, del, auto_remove, parallel, connections, date_order, folder.c_str()), delay);
		});
	}
	void run(double seconds, double dt = 0.05) {
		for (double t = 0; t < seconds; t += dt) {
			source->tick(dt);
			router.pump();
		}
	}
};

std::string field(const FormFields &f, const std::string &name) {
	for (const auto &p : f)
		if (p.first == name)
			return p.second;
	return "(absent)";
}

} // namespace

TEST(settings_are_read_with_defaults_for_what_is_missing) {
	const DownloadSettings s = parse_download_settings(json::parse(settings_body(true, false, true, 3, 12, 1)).value);
	CHECK(s.known);
	CHECK(s.unpack);
	CHECK(!s.delete_archives);
	CHECK(s.auto_remove);
	CHECK_EQ(s.parallel, 3);
	CHECK_EQ(s.connections, 12);
	CHECK_EQ(s.date_order, 1);
	CHECK_EQ(s.free, static_cast<int64_t>(442381631488));
	CHECK_EQ(s.folder, "/data/debrid-manager/downloads");
	const DownloadSettings d = parse_download_settings(json::parse("{}").value);
	CHECK(d.known);
	CHECK_EQ(d.parallel, 2);
	CHECK_EQ(d.free, static_cast<int64_t>(-1));
	CHECK(!parse_download_settings(json::parse("[1]").value).known);
	CHECK_EQ(parse_download_settings(json::parse("{\"date_order\":7}").value).date_order, 0);   // only 1 means month first, as the web page
}

// debrid-manager: Task 10b. Installing finished downloads: the service's auto_install and delete_after_install
TEST(install_settings_are_read_and_written_as_the_service_names_them) {
	const DownloadSettings s = parse_download_settings(json::parse("{\"auto_install\":true,\"delete_after_install\":false,\"install_destination\":\"/mnt/usb0/homebrew\"}").value);
	CHECK(s.auto_install);
	CHECK(!s.delete_after_install);
	CHECK_EQ(s.install_destination, "/mnt/usb0/homebrew");
	const DownloadSettings none = parse_download_settings(json::parse("{}").value);
	CHECK(!none.auto_install && !none.delete_after_install);

	auto source = std::make_shared<FixedSource>(Snapshot());
	ResultRouter router{*source};
	SettingsStore store{router};
	bool auto_install = false, delete_after = false;
	std::vector<FormFields> posts;
	source->respond([&](const Request &r) -> std::optional<FixedSource::Answer> {
		if (r.path != "settings")
			return std::nullopt;
		if (r.post) {
			posts.push_back(r.form);
			for (const auto &f : r.form) {
				if (f.first == "auto_install") auto_install = f.second == "1";
				if (f.first == "delete_after_install") delete_after = f.second == "1";
			}
		}
		return reply(200, std::string("{\"ok\":true,\"folder\":\"/data/x\",\"auto_install\":") + (auto_install ? "true" : "false") + ",\"delete_after_install\":" +
		                      (delete_after ? "true" : "false") + ",\"install_destination\":\"/data/homebrew\"}", 0.0);
	});
	store.load();
	for (int i = 0; i < 10; i++) {
		source->tick(0.1);
		router.pump();
	}
	CHECK(!store.value().auto_install);
	store.set_auto_install(true);
	CHECK(store.value().auto_install);   // at once
	store.set_delete_after_install(true);
	for (int i = 0; i < 10; i++) {
		source->tick(0.1);
		router.pump();
	}
	CHECK_EQ(posts.size(), static_cast<size_t>(2));
	CHECK_EQ(posts[0].size(), static_cast<size_t>(1));
	CHECK_EQ(field(posts[0], "auto_install"), "1");
	CHECK_EQ(field(posts[1], "delete_after_install"), "1");
	CHECK(store.value().auto_install && store.value().delete_after_install);
	CHECK_EQ(store.value().install_destination, "/data/homebrew");
	store.set_auto_install(false);
	for (int i = 0; i < 10; i++) {
		source->tick(0.1);
		router.pump();
	}
	CHECK_EQ(field(posts[2], "auto_install"), "0");
	CHECK(!store.value().auto_install);
	CHECK(store.value().delete_after_install);
}

TEST(steppers_walk_the_pages_options) {
	const std::vector<int> &c = connection_options();
	CHECK_EQ(c.front(), 0);
	CHECK_EQ(c.back(), 32);
	CHECK_EQ(connections_label(0), "Auto");
	CHECK_EQ(connections_label(8), "8");
	CHECK_EQ(stepped_option(c, 4, 1, false), 6);
	CHECK_EQ(stepped_option(c, 4, -1, false), 2);
	CHECK_EQ(stepped_option(c, 32, 1, false), 32);
	CHECK_EQ(stepped_option(c, 0, -1, false), 0);
	CHECK_EQ(stepped_option(c, 32, 1, true), 0);
	CHECK_EQ(stepped_option(c, 0, -1, true), 32);
	// a value the page never offered counts as the nearest smaller option
	CHECK_EQ(option_index(c, 5), option_index(c, 4));
	CHECK_EQ(stepped_option(c, 5, 1, false), 6);
	CHECK_EQ(stepped_option(parallel_options(), 2, 1, false), 3);
	CHECK_EQ(stepped_option(parallel_options(), 3, 1, false), 3);
	CHECK_EQ(stepped_option(parallel_options(), 3, 1, true), 1);
	CHECK_EQ(stepped_option(parallel_options(), 9, 0, false), 3);
	CHECK_EQ(std::string(date_order_label(0)), "DD/MM/YY");
	CHECK_EQ(std::string(date_order_label(1)), "MM/DD/YY");
}

TEST(loading_fills_the_store) {
	Rig r;
	CHECK(!r.store.value().known);
	r.store.load();
	CHECK(r.store.loading());
	r.run(0.2);
	CHECK(!r.store.loading());
	CHECK(r.store.value().known);
	CHECK(r.store.value().unpack);
	CHECK_EQ(r.store.value().connections, 4);
	// a second load while one is in flight is not sent twice
	Rig s;
	s.delay = 1.0;
	s.store.load();
	s.store.load();
	s.run(2.0);
	CHECK_EQ(s.gets, 1);
}

TEST(each_change_writes_exactly_the_field_the_web_page_writes) {
	Rig r;
	r.store.load();
	r.run(0.2);
	r.store.set_unpack(false);
	r.store.set_delete_archives(true);
	r.store.set_auto_remove(true);
	r.store.set_parallel(3);
	r.store.set_connections(0);
	r.store.set_date_order(1);
	r.store.set_folder("/mnt/usb0/PS5");
	r.run(1.0);
	CHECK_EQ(r.posts.size(), static_cast<size_t>(7));
	CHECK_EQ(r.posts[0].size(), static_cast<size_t>(1));
	CHECK_EQ(field(r.posts[0], "unpack"), "0");
	CHECK_EQ(field(r.posts[1], "delete"), "1");
	CHECK_EQ(field(r.posts[2], "auto_remove_completed"), "1");
	CHECK_EQ(field(r.posts[3], "parallel"), "3");
	CHECK_EQ(field(r.posts[4], "connections"), "0");
	CHECK_EQ(field(r.posts[5], "date_order"), "1");
	CHECK_EQ(field(r.posts[6], "folder"), "/mnt/usb0/PS5");
	// every post is a POST to settings with no other field
	for (const FormFields &f : r.posts)
		CHECK_EQ(f.size(), static_cast<size_t>(1));
	// the service's answer is the truth
	const DownloadSettings &s = r.store.value();
	CHECK(!s.unpack);
	CHECK(s.delete_archives);
	CHECK(s.auto_remove);
	CHECK_EQ(s.parallel, 3);
	CHECK_EQ(s.connections, 0);
	CHECK_EQ(s.date_order, 1);
	CHECK_EQ(s.folder, "/mnt/usb0/PS5");
	CHECK_EQ(r.store.take_saved_folder(), "/mnt/usb0/PS5");
	CHECK_EQ(r.store.take_saved_folder(), "");
	CHECK(r.store.take_saved());
	CHECK(!r.store.take_saved());
	CHECK(!r.store.saving());
}

TEST(a_change_shows_at_once_and_is_undone_when_the_service_refuses) {
	Rig r;
	r.store.load();
	r.run(0.2);
	r.refuse = true;
	r.store.set_folder("/etc");
	CHECK_EQ(r.store.value().folder, "/etc");   // at once
	CHECK(r.store.saving());
	r.run(1.0);
	CHECK_EQ(r.store.value().folder, "/data/debrid-manager/downloads");
	CHECK(!r.store.saving());
	CHECK_EQ(r.store.take_error(), r.refuse_text);
	CHECK_EQ(r.store.take_error(), "");
	CHECK_EQ(r.store.take_saved_folder(), "");
}

TEST(two_quick_changes_both_stick) {
	Rig r;
	r.store.load();
	r.run(0.2);
	r.delay = 0.3;
	r.store.set_parallel(1);
	r.store.set_connections(16);
	r.run(1.0);
	CHECK_EQ(r.store.value().parallel, 1);
	CHECK_EQ(r.store.value().connections, 16);
}

TEST(a_load_that_was_in_flight_does_not_undo_a_change) {
	Rig r;
	r.delay = 0.4;
	r.store.load();
	r.run(0.1);
	r.store.set_unpack(false);
	r.run(2.0);
	CHECK(!r.store.value().unpack);
}

TEST(a_failed_first_load_says_so) {
	Rig r;
	r.source->respond([](const Request &) -> std::optional<FixedSource::Answer> { return reply(500, "{\"ok\":false,\"error\":\"disk error\"}"); });
	r.store.load();
	r.run(0.3);
	CHECK(!r.store.value().known);
	CHECK_EQ(r.store.take_error(), "disk error");
}

// ---------- service update ----------

namespace {
struct UpdateRig {
	std::shared_ptr<FixedSource> source = std::make_shared<FixedSource>(Snapshot());
	ResultRouter router{*source};
	ServiceUpdate update{router};
	std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(std::getenv("DM_FIXTURES") ? std::getenv("DM_FIXTURES") : ".");
	UpdateRig() {
		auto svc = service;
		source->respond([svc](const Request &r) { return (*svc)(r); });
	}
	void run(double seconds, double dt = 0.05) {
		for (double t = 0; t < seconds; t += dt) {
			source->tick(dt);
			router.pump();
		}
	}
};
} // namespace

TEST(an_up_to_date_service_says_so) {
	UpdateRig r;
	r.update.check(true);
	CHECK(r.update.view().phase == UpdatePhase::Checking);
	CHECK(r.update.busy());
	r.run(0.2);
	CHECK(r.update.view().phase == UpdatePhase::UpToDate);
	CHECK_EQ(r.update.view().text, "Up to date (2.0.0)");
	CHECK(!r.update.can_install());
	CHECK_EQ(r.update.take_announcement(), "Up to date (2.0.0)");
	CHECK_EQ(r.update.take_announcement(), "");
	CHECK_EQ(r.service->requests.back().path, "update?fresh=1");
}

TEST(a_quiet_check_asks_without_fresh_and_says_nothing_when_current) {
	UpdateRig r;
	r.update.check(false);
	r.run(0.2);
	CHECK_EQ(r.service->requests.back().path, "update");
	CHECK_EQ(r.update.take_announcement(), "");
}

TEST(a_newer_release_can_be_installed) {
	UpdateRig r;
	r.service->body("update?", "{\"ok\":true,\"current\":\"2.0.0\",\"latest\":\"v2.1.0\",\"newer\":true,\"url\":\"u\",\"name\":\"n\",\"published\":\"p\",\"error\":\"\",\"checked_ago_s\":3}");
	r.update.check(true);
	r.run(0.2);
	CHECK(r.update.view().phase == UpdatePhase::Available);
	CHECK_EQ(r.update.view().text, "Update available: v2.1.0");
	CHECK(r.update.can_install());
	CHECK_EQ(r.update.take_announcement(), "Update available: v2.1.0");
	r.update.install();
	CHECK(r.update.view().phase == UpdatePhase::Installing);
	CHECK(r.update.busy());
	r.run(0.2);
	CHECK(r.update.view().phase == UpdatePhase::Restarting);
	CHECK_EQ(r.update.view().version, "v2.1.0");
	CHECK(r.service->requests.back().post);
	CHECK_EQ(r.service->requests.back().path, "update");
	// the service comes back with the new version
	r.update.observe("2.0.0");
	CHECK(r.update.view().phase == UpdatePhase::Restarting);
	r.update.observe("2.1.0");
	CHECK(r.update.view().phase == UpdatePhase::UpToDate);
	CHECK_EQ(r.update.view().text, "Updated to 2.1.0");
}

TEST(install_needs_a_known_newer_release) {
	UpdateRig r;
	r.update.install();
	CHECK(r.update.view().phase == UpdatePhase::Idle);
	CHECK(r.service->requests.empty());
}

TEST(a_failed_install_and_a_failed_check_say_why) {
	UpdateRig r;
	r.service->body("update?", "{\"ok\":true,\"current\":\"2.0.0\",\"latest\":\"v2.1.0\",\"newer\":true,\"error\":\"\"}");
	r.update.check(true);
	r.run(0.2);
	r.service->fail("update", "the payload manager is not running", 409);
	r.update.install();
	r.run(0.2);
	CHECK(r.update.view().phase == UpdatePhase::InstallFailed);
	CHECK_EQ(r.update.view().text, "Update failed: the payload manager is not running");
	CHECK(!r.update.busy());
	UpdateRig e;
	e.service->body("update?", "{\"ok\":true,\"current\":\"2.0.0\",\"latest\":\"\",\"newer\":false,\"error\":\"GitHub refused for now (rate limit), try later\"}");
	e.update.check(true);
	e.run(0.2);
	CHECK(e.update.view().phase == UpdatePhase::CheckFailed);
	CHECK_EQ(e.update.view().text, "Could not check: GitHub refused for now (rate limit), try later");
	CHECK_EQ(e.update.take_announcement(), "Update check: GitHub refused for now (rate limit), try later");
	UpdateRig f;
	f.service->fail("update", "boom", 500);
	f.update.check(true);
	f.run(0.2);
	CHECK(f.update.view().phase == UpdatePhase::CheckFailed);
}

TEST(only_one_check_at_a_time) {
	UpdateRig r;
	r.service->slow("update", 1.0);
	r.update.check(true);
	r.update.check(true);
	r.run(2.0);
	CHECK_EQ(r.service->requests.size(), static_cast<size_t>(1));
}

TEST(the_title_update_placeholder_does_nothing_and_says_so) {
	PlaceholderTitleUpdater p;
	const TitleUpdateState s = p.state();
	CHECK(s.phase == TitleUpdatePhase::Unavailable);
	CHECK(!s.can_check());
	CHECK(!s.can_install());
	CHECK(!s.text.empty());
	p.check();
	p.install();
	p.update(1.0);
	CHECK(p.state().phase == TitleUpdatePhase::Unavailable);
	TitleUpdateState a;
	a.phase = TitleUpdatePhase::Available;
	a.installable = true;
	CHECK(a.can_check());
	CHECK(a.can_install());
	a.phase = TitleUpdatePhase::Installing;
	a.installable = false;
	CHECK(!a.can_check());
	CHECK(!a.can_install());
	CHECK(a.busy());
}

TEST_MAIN()
