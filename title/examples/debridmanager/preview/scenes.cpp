/*
 * Debrid Manager - the Mac preview's scenes.
 *
 * Adding a scene is one line in DM_SCENES below: DM_SCENE(name, description, input, factory), or DM_SCENE_AT(name, description,
 * input, frames, factory) for a scene that must be written at a given frame (mid-motion). `input` is the
 * scene's own pad script ("cross,down", as --input takes it; "" for none): preview.sh plays it unless --input
 * is given. The factory gets a
 * SceneEnv (the fake service's port, the fixtures folder) and returns a SceneSetup: the data source the shell
 * reads (a FixedSource holding a Snapshot built by hand, so the scene renders without a live service), the
 * section it opens on and the Reduce motion setting. Then
 *
 *   title/tools/preview.sh <name> [--daemon] [--input down,down,cross] [--out file.png] [--frames N]
 *
 * draws it. Scenes that need the service pass --daemon (preview.sh starts tests/fake_daemon.py and hands
 * the port over); scenes that read fixtures need nothing.
 *
 * Copyright (C) 2026 JohninNL
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "preview.hpp"

#include "../core/fixture_service.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace dm::preview {

namespace {

// ---- the data the scenes show: Snapshots built by hand ----

json::Value parse(const char *text) {
	json::ParseResult r = json::parse(text);
	if (!r.ok)
		throw std::runtime_error(std::string("scene data: ") + r.error);
	return r.value;
}

Snapshot connected() {
	Snapshot s;
	s.seq = 1;
	s.at_ms = 10000;
	s.daemon.state = DaemonState::Connected;
	s.daemon.port = 8089;
	s.daemon.health.ok = true;
	s.daemon.health.version = kAppVersion;
	s.daemon.health.app = kAppName;
	s.status.value = parse(
	    "{\"ok\":true,\"default_folder\":\"/data/debrid-manager/downloads\",\"providers\":{"
	    "\"torbox\":{\"title\":\"TorBox\",\"logged_in\":false},"
	    "\"realdebrid\":{\"title\":\"Real-Debrid\",\"logged_in\":false},"
	    "\"premiumize\":{\"title\":\"Premiumize\",\"logged_in\":false}}}");
	s.status.at_ms = 10000;
	s.space.value = parse("{\"ok\":true,\"free\":442381631488,\"need\":0,\"fits\":true}");
	s.space.at_ms = 10000;
	s.space_folder = "/data/debrid-manager/downloads";
	s.jobs.value = parse("{\"parallel\":2,\"connections\":4,\"jobs\":[]}");
	s.jobs.at_ms = 10000;
	return s;
}

Snapshot waiting() {
	Snapshot s;
	s.seq = 1;
	s.daemon.state = DaemonState::Waiting;
	s.daemon.started = true;
	return s;
}

SceneSetup with(Snapshot first, std::optional<SectionId> section = std::nullopt) {
	SceneSetup setup;
	setup.source = std::make_shared<FixedSource>(std::move(first));
	setup.section = section;
	return setup;
}

SceneSetup startup_connecting(const SceneEnv &) { return with(waiting()); }

SceneSetup startup_converging(const SceneEnv &) {
	auto source = std::make_shared<FixedSource>(waiting());
	// the service answers 1.5 s in: at the default frame the strands are half way home
	source->at(1.5, connected());
	SceneSetup setup;
	setup.source = source;
	return setup;
}

// A failure with its own words and one button: the loader took the connection and not the file
SceneSetup startup_error(const SceneEnv &) {
	Snapshot s;
	s.seq = 1;
	s.daemon.state = DaemonState::Failed;
	s.daemon.reason = "The payload loader did not accept the Debrid Manager service. Start it again, then choose Try again.";
	return with(s);
}

// debrid-manager: loader help. No payload loader answers: the sentence alone in the normal text colour (no headline), Getting started (Cross) and Try again (Square)
SceneSetup startup_no_loader(const SceneEnv &) {
	Snapshot s;
	s.seq = 1;
	s.daemon.state = DaemonState::Failed;
	s.daemon.reason = kNoLoaderText;
	s.daemon.no_loader = true;
	return with(s);
}

SceneSetup startup_reduced(const SceneEnv &) {
	SceneSetup setup = with(waiting());
	setup.reduced_motion = true;
	return setup;
}

// No account: what the list on the left holds then
SceneSetup rail_none(const SceneEnv &) { return with(connected(), SectionId::Downloads); }

SceneSetup shell_downloads_active(const SceneEnv &) {
	Snapshot s = connected();
	s.status.value = parse(
	    "{\"ok\":true,\"default_folder\":\"/data/debrid-manager/downloads\",\"providers\":{"
	    "\"torbox\":{\"title\":\"TorBox\",\"logged_in\":true},"
	    "\"realdebrid\":{\"title\":\"Real-Debrid\",\"logged_in\":false},"
	    "\"premiumize\":{\"title\":\"Premiumize\",\"logged_in\":true}}}");
	s.jobs.value = parse(
	    "{\"parallel\":2,\"connections\":4,\"jobs\":["
	    "{\"id\":1,\"kind\":\"url\",\"state\":\"downloading\",\"name\":\"Drift.Orbit.2.PS4.PKG\",\"total\":16106127360,\"done\":7247757312,\"speed\":36700160},"
	    "{\"id\":2,\"kind\":\"url\",\"state\":\"downloading\",\"name\":\"Paper.Comet.update.pkg\",\"total\":2147483648,\"done\":429496730,\"speed\":12582912},"
	    "{\"id\":3,\"kind\":\"url\",\"state\":\"done\",\"name\":\"Nightfall.Loop.v1.04.pkg\",\"total\":8589934592,\"done\":8589934592,\"speed\":0}]}");
	s.summary.total = 3;
	s.summary.active = 2;
	s.summary.speed = 36700160 + 12582912;
	return with(s, SectionId::Downloads);
}

SceneSetup shell_update_failed(const SceneEnv &) {
	Snapshot s = connected();
	s.daemon.warning = "The running service is older than this app. Start a payload loader, or update Debrid Manager in Payload Manager, then "
	                   "reopen Debrid Manager.";
	return with(s, SectionId::Downloads);
}

// ---- the provider libraries (Task 6): a FixtureService answers from title/tests/fixtures/ ----

// A connected service whose status is a fixture: signed in to every provider, or to none
Snapshot library_snapshot(const SceneEnv &env, bool signed_in) {
	Snapshot s = connected();
	const std::string status = env.read_fixture(signed_in ? "status-signed-in.json" : "status-signed-out.json");
	if (!status.empty())
		s.status.value = parse(status.c_str());
	return s;
}

SceneSetup library(const SceneEnv &env, SectionId section, bool signed_in, std::function<void(FixtureService &)> tune = nullptr,
                   std::function<void(Snapshot &)> shape = nullptr) {
	Snapshot first = library_snapshot(env, signed_in);
	if (shape)
		shape(first);
	auto source = std::make_shared<FixedSource>(first);
	auto service = std::make_shared<FixtureService>(env.fixtures_dir);
	if (tune)
		tune(*service);
	source->respond([service](const Request &request) { return (*service)(request); });
	SceneSetup setup;
	setup.source = source;
	setup.section = section;
	return setup;
}

SceneSetup library_torbox(const SceneEnv &env) { return library(env, SectionId::TorBox, true); }

// debrid-manager: direct install. A pack of three packages in front, and what the service says about each
const char *const kPackageList =
    "{\"success\":true,\"data\":[{\"id\":900,\"name\":\"Harbor Tales Complete PS5\",\"size\":61000000000,\"created_at\":\"2027-01-01T10:00:00Z\",\"download_present\":true,\"files\":["
    "{\"id\":1,\"name\":\"Harbor Tales Complete PS5/PPSA01234-base.pkg\",\"short_name\":\"PPSA01234-base.pkg\",\"size\":52000000000},"
    "{\"id\":2,\"name\":\"Harbor Tales Complete PS5/PPSA01234-update-1.08.pkg\",\"short_name\":\"PPSA01234-update-1.08.pkg\",\"size\":8000000000},"
    "{\"id\":3,\"name\":\"Harbor Tales Complete PS5/PPSA01234-dlc.pkg\",\"short_name\":\"PPSA01234-dlc.pkg\",\"size\":1000000000}]}]}";
SceneSetup install_pack(const SceneEnv &env, const char *check, bool helper = true) {
	return library(env, SectionId::TorBox, true, [check, helper](FixtureService &service) {
		service.body("list?kind=torrents", kPackageList);
		if (check)
			service.body("install/check", check);
		else
			service.hold("install/check");
		if (!helper)
			service.fail("install", "The payload loader (port 9021) is not running. Start it, or download the file instead.", 503);
	});
}
SceneSetup install_checking(const SceneEnv &env) { return install_pack(env, nullptr); }
SceneSetup install_plain(const SceneEnv &env) { return install_pack(env, "{\"ok\":true,\"kind\":\"base\",\"refuse\":null,\"questions\":[]}"); }
SceneSetup install_questions(const SceneEnv &env) {
	return install_pack(env, "{\"ok\":true,\"kind\":\"base\",\"refuse\":null,\"questions\":["
	                         "{\"code\":\"older\",\"text\":\"Version 01.080 is installed. This package is the older version 01.000.\"},"
	                         "{\"code\":\"space\",\"text\":\"About 60.0 GB is needed and 41.2 GB is free on the console. It can still fit if the PS5 installs to another drive.\"}]}");
}
SceneSetup install_refused(const SceneEnv &env) {
	return install_pack(env, "{\"ok\":true,\"kind\":\"patch\",\"refuse\":{\"code\":\"base_missing\",\"text\":\"Install the base game first.\"},\"questions\":[]}");
}
SceneSetup install_no_helper(const SceneEnv &env) { return install_pack(env, "{\"ok\":true,\"kind\":\"base\",\"refuse\":null,\"questions\":[]}", false); }

// debrid-manager: smart space. What the service says about room: the default folder cannot hold the selection (and 1 GB is still to
// arrive there), the other drives that hold it, the roomiest listed last on purpose (the question sorts them), one that is too small
const char *const kSpaceNow = R"({"ok":true,"free":192188399616,"free_now":442381631488,"pending":250193231872,"need":0,"fits":true,"root":"/data"})";
const char *const kSpaceShort =
    R"({"ok":true,"free":1288490188,"free_now":2362232012,"pending":1073741824,"need":25769803776,"fits":false,"why":"space","root":"/data","drives":[)"
    R"({"root":"/mnt/usb0","folder":"/mnt/usb0/debrid-manager/downloads","free":214748364800,"free_now":214748364800,"need":25769803776,"fits":true},)"
    R"({"root":"/mnt/usb1","folder":"/mnt/usb1/debrid-manager/downloads","free":4294967296,"free_now":4294967296,"need":25769803776,"fits":false},)"
    R"({"root":"/mnt/ext0","folder":"/mnt/ext0/debrid-manager/downloads","free":536870912000,"free_now":536870912000,"need":25769803776,"fits":true}]})";
const char *const kSpaceNone =
    R"({"ok":true,"free":1288490188,"free_now":2362232012,"pending":1073741824,"need":25769803776,"fits":false,"why":"space","root":"/data","drives":[)"
    R"({"root":"/mnt/usb0","folder":"/mnt/usb0/debrid-manager/downloads","free":10737418240,"free_now":10737418240,"need":25769803776,"fits":false},)"
    R"({"root":"/mnt/usb1","folder":"/mnt/usb1/debrid-manager/downloads","free":4294967296,"free_now":4294967296,"need":25769803776,"fits":false}]})";
SceneSetup library_space(const SceneEnv &env, const char *answer) {
	return library(env, SectionId::TorBox, true, [answer](FixtureService &s) { s.body("space?", answer); },
	               [](Snapshot &snapshot) { snapshot.space.value = parse(kSpaceNow); snapshot.space.at_ms = 5000; });
}
// The default folder is on an extended drive and a download is still to arrive: the strip names the drive and shortens "after downloads"
// to "after queue" when the longer words would crowd the section's title
SceneSetup shell_space_drive(const SceneEnv &env) {
	return library(env, SectionId::RealDebrid, true, nullptr, [](Snapshot &snapshot) {
		snapshot.space.value = parse(R"({"ok":true,"free":192188399616,"free_now":442381631488,"pending":250193231872,"root":"/mnt/ext1"})");
		snapshot.space.at_ms = 5000;
		snapshot.summary.active = 3;
		snapshot.summary.speed = 53ll * 1024 * 1024;
	});
}
SceneSetup library_space_fits(const SceneEnv &env) { return library_space(env, kSpaceShort); }
SceneSetup library_space_none(const SceneEnv &env) { return library_space(env, kSpaceNone); }
// debrid-manager: the focus light with Reduce motion on: it still sits on the focused card, with no breathing and no travel
SceneSetup library_torbox_reduced(const SceneEnv &env) {
	SceneSetup setup = library(env, SectionId::TorBox, true);
	setup.reduced_motion = true;
	return setup;
}
// debrid-manager: Polish P6. The frame-time readout, top right: a steady 60 fps with a slow frame now and then (debridmanager.cpp feeds it)
SceneSetup frametime_overlay(const SceneEnv &env) {
	SceneSetup setup = library(env, SectionId::TorBox, true);
	setup.frame_readout = true;
	return setup;
}
SceneSetup library_premiumize(const SceneEnv &env) { return library(env, SectionId::Premiumize, true); }
// debrid-manager: the live search, with made-up results. TorBox says what it has; AllDebrid has no such check
const char *const kSearchHits =
    R"({"ok":true,"query":"","platform":"ps5","provider":"%P","cached_from_cache":false,"generated_at":1798243200,"stale":false,"sources":{"knaben":"ok","btdig":"skipped"},"hits":[)"
    R"({"hash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","title":"Harbor Tales v01.080 PS5 PKG","size":52000000000,"seeders":184,"date":"2026-12-24","source":"knaben","origin":"Sample","magnet":"magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","files":["PPSA01234-base.pkg"],"checked":%C,"cached":%C},)"
    R"({"hash":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","title":"Lantern Road Deluxe Edition with a rather long name that has to be cut somewhere PS5","size":38654705664,"seeders":97,"date":"2026-12-20","source":"knaben","origin":"Sample","magnet":"magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","files":["Lantern Road Deluxe Edition/PPSA01235.7z"],"checked":%C,"cached":%C},)"
    R"({"hash":"cccccccccccccccccccccccccccccccccccccccc","title":"Paper Comet PS5","size":9663676416,"seeders":12,"date":"2026-11-02","source":"btdig","origin":"","magnet":"magnet:?xt=urn:btih:cccccccccccccccccccccccccccccccccccccccc","files":[],"checked":%C,"cached":false}]})";
SceneSetup live_search(const SceneEnv &env, const char *provider, bool checks, std::function<void(FixtureService &)> more = nullptr) {
	std::string hits = kSearchHits;
	for (const auto &[mark, with] : {std::pair<std::string, std::string>{"%P", provider}, {"%C", checks ? "true" : "false"}})
		for (size_t at = hits.find(mark); at != std::string::npos; at = hits.find(mark))
			hits.replace(at, mark.size(), with);
	return library(env, SectionId::Search, true, [hits, more](FixtureService &s) {
		               s.body("search?", hits);
		               if (more)
			               more(s);
	               },
	               [checks](Snapshot &s) {
		               if (!checks)
			               s.status.value = parse(R"({"ok":true,"providers":{"alldebrid":{"logged_in":true}}})");
	               });
}
SceneSetup search_torbox(const SceneEnv &env) { return live_search(env, "torbox", true); }
SceneSetup search_alldebrid(const SceneEnv &env) { return live_search(env, "alldebrid", false); }

// ✕ on a result that TorBox has: it is added, and its files open over the results as in the library
SceneSetup search_files(const SceneEnv &env) {
	return live_search(env, "torbox", true, [](FixtureService &s) {
		s.body("search/add",
		       R"({"ok":true,"provider":"torbox","id":"5005","added":true,"data":{"id":5005,"name":"Harbor Tales v01.080 PS5 PKG","size":52018874368,)"
		       R"("created_at":"2026-12-26T14:07:00Z","download_state":"cached","download_present":true,"download_finished":true,"files":[)"
		       R"({"id":0,"name":"Harbor Tales/PPSA01234-base.pkg","short_name":"PPSA01234-base.pkg","size":49392123904},)"
		       R"({"id":1,"name":"Harbor Tales/PPSA01234-update.pkg","short_name":"PPSA01234-update.pkg","size":2608582656},)"
		       R"({"id":2,"name":"Harbor Tales/Soft/Homebrew-Loader.pkg","short_name":"Homebrew-Loader.pkg","size":18168015},)"
		       R"({"id":3,"name":"Harbor Tales/readme.txt","short_name":"readme.txt","size":2048}]}})");
		s.body("install/check", R"({"ok":true,"refuse":null,"questions":[]})");
	});
}
SceneSetup search_files_late(const SceneEnv &env) {
	return live_search(env, "torbox", true, [](FixtureService &s) { s.body("search/add", R"({"ok":true,"provider":"torbox","id":"5005","added":true})"); });
}
SceneSetup search_files_many(const SceneEnv &env) {
	return live_search(env, "torbox", true, [](FixtureService &s) {
		std::string files;
		for (int i = 1; i <= 24; i++) {
			const std::string n = (i < 10 ? "0" : "") + std::to_string(i);
			files += (i > 1 ? "," : "") + std::string("{\"id\":") + std::to_string(i) + ",\"name\":\"Harbor Tales/Part " + n + ".7z\",\"short_name\":\"Part " + n +
			         ".7z\",\"size\":2147483648}";
		}
		s.body("search/add", R"({"ok":true,"provider":"torbox","id":"5005","added":true,"data":{"id":5005,"name":"Harbor Tales v01.080 PS5 PKG","size":51539607552,)"
		                     R"("created_at":"2026-12-26T14:07:00Z","download_state":"cached","download_present":true,"download_finished":true,"files":[)" +
		                         files + "]}}");
	});
}
SceneSetup search_files_one(const SceneEnv &env) {
	return live_search(env, "torbox", true, [](FixtureService &s) {
		s.body("search/add", R"({"ok":true,"provider":"torbox","id":"5006","added":true,"data":{"id":5006,"name":"Lantern Road Deluxe Edition","size":38654705664,)"
		                     R"("created_at":"2026-12-26T14:07:00Z","download_state":"cached","download_present":true,"download_finished":true,"files":[)"
		                     R"({"id":0,"name":"Lantern Road Deluxe Edition/PPSA01235.7z","short_name":"PPSA01235.7z","size":38654705664}]}})");
	});
}
SceneSetup search_opening(const SceneEnv &env) {
	return live_search(env, "torbox", true, [](FixtureService &s) { s.hold("search/add"); });
}

SceneSetup library_alldebrid(const SceneEnv &env) { return library(env, SectionId::AllDebrid, true); }
SceneSetup library_realdebrid(const SceneEnv &env) { return library(env, SectionId::RealDebrid, true); }
SceneSetup library_loading(const SceneEnv &env) {
	return library(env, SectionId::TorBox, true, [](FixtureService &s) { s.hold("list").hold("rd/").hold("pm/"); });
}
SceneSetup library_error(const SceneEnv &env) {
	return library(env, SectionId::TorBox, true, [](FixtureService &s) { s.fail("list", "TorBox did not answer (HTTP 502)"); });
}
// A Real-Debrid library of 5,000 torrents that arrives a page at a time: the first `shown` are in, the next page never comes. The names are
// ordinary releases (none says PS4), so a PS4 filter matches nothing yet.
std::string rd_page(const Request &r, int shown, int total) {
	std::string out = "{\"ok\":true,\"total\":" + std::to_string(total) + ",\"data\":[";
	if (r.path.find("page=1") != std::string::npos) {
		for (int i = 0; i < shown; i++) {
			if (i)
				out += ",";
			const int day = 1 + i % 28;
			out += "{\"id\":\"RD" + std::to_string(i) + "\",\"filename\":\"Library.Release." + std::to_string(5000 - i) + ".Edition\",\"bytes\":" +
			       std::to_string(1073741824LL * (2 + i % 40)) + ",\"status\":\"downloaded\",\"added\":\"2026-11-" + (day < 10 ? "0" : "") + std::to_string(day) +
			       "T10:00:00.000Z\",\"links\":[\"https://real-debrid.com/d/" + std::to_string(i) + "\"]}";
		}
	}
	return out + "]}";
}
SceneSetup library_paging(const SceneEnv &env) {
	return library(env, SectionId::RealDebrid, true, [](FixtureService &s) {
		s.hold("rd/torrents?limit=1000&page=2");   // the next page is on its way
		s.generate("rd/torrents", [](const Request &r) { return rd_page(r, 30, 5000); });
		s.generate("rd/downloads", [](const Request &) { return std::string("{\"ok\":true,\"total\":0,\"data\":[]}"); });
	});
}

// debrid-manager: automatic refresh. A TorBox library of 12 torrents, newest first as the provider lists them. After the first load, a page
// asked with the cache bypassed (a refresh, not the load) also holds a download that arrived since: "Fresh.Arrival.PS5.v1.000".
std::string torbox_newest_first(const Request &r, bool arrival) {
	std::string out = "{\"success\":true,\"data\":[";
	const int count = arrival ? 13 : 12;
	for (int i = 0; i < count; i++) {
		const bool fresh_one = arrival && i == 0;
		const int n = arrival ? i - 1 : i;   // 11 .. 0 below the new one
		const std::string name = fresh_one ? "Fresh.Arrival.PS5.v1.000" : "Library.Release." + std::to_string(12 - n) + ".PS" + (n % 2 ? "4" : "5");
		const int day = fresh_one ? 12 : 11 - n;
		if (i)
			out += ",";
		out += "{\"id\":" + std::to_string(fresh_one ? 900 : 100 + n) + ",\"name\":\"" + name + "\",\"size\":" +
		       std::to_string(1073741824LL * (3 + (fresh_one ? 5 : n))) + ",\"created_at\":\"2026-12-" + (day < 10 ? "0" : "") + std::to_string(day) +
		       "T09:00:00Z\",\"download_present\":true,\"download_state\":\"cached\",\"files\":[{\"id\":1,\"name\":\"" + name + ".pkg\",\"size\":1}]}";
	}
	(void)r;
	return out + "]}";
}
// The service answers the load with the 12, and every request that bypasses the cache with the 13 (unless `fail`: then with an error)
SceneSetup library_refreshing(const SceneEnv &env, bool fail, double after_s, double skip_s) {
	SceneSetup setup = library(env, SectionId::TorBox, true, [fail](FixtureService &s) {
		if (fail)
			s.fail("list?kind=torrents&limit=250&offset=0&fresh=1", "TorBox is busy");
		s.generate("list?kind=webdl", [](const Request &) { return std::string("{\"success\":true,\"data\":[]}"); });
		s.generate("list?kind=usenet", [](const Request &) { return std::string("{\"success\":true,\"data\":[]}"); });
		s.generate("list?kind=torrents", [](const Request &r) { return torbox_newest_first(r, r.path.find("fresh=1") != std::string::npos); });
	});
	// the minutes between the load and the refresh pass in a moment
	if (auto fixed = std::dynamic_pointer_cast<FixedSource>(setup.source))
		fixed->skip_clock(after_s, skip_s);
	return setup;
}
// A refresh found a download that arrived in the cloud: it is on top, a short note says so, and the header says the library is current
SceneSetup library_refreshed(const SceneEnv &env) { return library_refreshing(env, false, 2.0, 125.0); }
// A refresh that failed says nothing: the library stays as it was and its age shows quietly under the status line
SceneSetup library_stale(const SceneEnv &env) { return library_refreshing(env, true, 2.0, 185.0); }

SceneSetup library_partial(const SceneEnv &env) {
	return library(env, SectionId::TorBox, true, [](FixtureService &s) { s.fail("list?kind=usenet", "usenet is unavailable right now"); });
}

// ---- Settings and accounts (Task 8): fixtures for the status, the settings, the sign-in, the update and the folders ----

// A connected service whose status is a fixture, a few hours into its run
Snapshot settings_snapshot(const SceneEnv &env, const char *status_file) {
	Snapshot s = connected();
	s.daemon.health.uptime_s = 3 * 3600 + 12 * 60;
	const std::string status = env.read_fixture(status_file);
	if (!status.empty())
		s.status.value = parse(status.c_str());
	return s;
}

SceneSetup settings_scene(const SceneEnv &env, const char *status_file, std::optional<SectionId> section = SectionId::Settings, std::function<void(FixtureService &)> tune = nullptr,
                          bool reduced = false) {
	auto source = std::make_shared<FixedSource>(settings_snapshot(env, status_file));
	auto service = std::make_shared<FixtureService>(env.fixtures_dir);
	if (tune)
		tune(*service);
	source->respond([service](const Request &request) { return (*service)(request); });
	SceneSetup setup;
	setup.source = source;
	setup.section = section;
	setup.reduced_motion = reduced;
	return setup;
}

SceneSetup settings_accounts(const SceneEnv &env) { return settings_scene(env, "status-accounts.json"); }
// No account: the app opens this page by itself, with "Connect a service". And all four connected
SceneSetup accounts_none(const SceneEnv &env) { return settings_scene(env, "status-signed-out.json", std::nullopt); }
SceneSetup accounts_four(const SceneEnv &env) { return settings_scene(env, "status-signed-in.json"); }
// The list on the left with one service, and with all four
SceneSetup rail_one(const SceneEnv &env) { return settings_scene(env, "status-accounts.json", std::nullopt); }
SceneSetup rail_four(const SceneEnv &env) { return settings_scene(env, "status-signed-in.json", SectionId::Downloads); }
SceneSetup settings_accounts_refused(const SceneEnv &env) { return settings_scene(env, "status-refused.json"); }
SceneSetup library_refused(const SceneEnv &env) { return settings_scene(env, "status-refused.json", SectionId::AllDebrid); }
SceneSetup settings_page(const SceneEnv &env) { return settings_scene(env, "status-accounts.json"); }
// A console without ShadowMountPlus: the service's installs answer says so, and "Install automatically" says it needs it (the page
// asks twice, three seconds apart, before it says so)
SceneSetup settings_downloads_no_smp(const SceneEnv &env) {
	return settings_scene(env, "status-accounts.json", SectionId::Settings, [&env](FixtureService &s) { s.body("installs", env.read_fixture("installs-no-smp.json")); });
}
// debrid-manager: Task 9. Settings > Service and updates with the title's own update in one state: the service answers GET and POST
// title/update with the fixture. The pad focuses the update's card (the first row under the tabs). A fixture with a newer version brings
// up the question at the start first: its scenes answer it.
SceneSetup title_update_scene(const SceneEnv &env, const char *fixture, std::optional<SectionId> section = SectionId::Settings) {
	return settings_scene(env, "status-accounts.json", section, [&env, fixture](FixtureService &s) { s.body("title/update", env.read_fixture(fixture)); });
}
SceneSetup update_prompt_scene(const SceneEnv &env) { return title_update_scene(env, "title-update-available.json", SectionId::TorBox); }
SceneSetup settings_update_current(const SceneEnv &env) { return title_update_scene(env, "title-update-current.json"); }
SceneSetup settings_update_available(const SceneEnv &env) { return title_update_scene(env, "title-update-available.json"); }
SceneSetup settings_update_progress(const SceneEnv &env) { return title_update_scene(env, "title-update-downloading.json"); }
SceneSetup settings_update_ready(const SceneEnv &env) { return title_update_scene(env, "title-update-ready.json"); }
SceneSetup settings_update_failed(const SceneEnv &env) { return title_update_scene(env, "title-update-failed.json"); }

// No account yet: the app opened Settings > Accounts, and Cross on TorBox starts the sign-in, whose card shows the code the
// service handed out. With `done`, the service reports the account signed in on the first poll (two seconds in), and
// its status then names the account.
SceneSetup signin_scene(const SceneEnv &env, bool done, bool reduced = false) {
	auto source = std::make_shared<FixedSource>(settings_snapshot(env, "status-signed-out.json"));
	const auto make = [&env](const char *file) {
		auto service = std::make_shared<FixtureService>(env.fixtures_dir);
		service->body("signin?", env.read_fixture(file));
		return service;
	};
	auto base = std::make_shared<FixtureService>(env.fixtures_dir);
	auto waiting = make("signin-waiting.json");
	auto success = make("signin-success.json");
	source->respond([base, waiting, success, done](const Request &request) {
		if (!request.post && request.path.compare(0, 7, "signin?") == 0)
			return done ? (*success)(request) : (*waiting)(request);
		return (*base)(request);
	});
	if (done) {
		Snapshot later = settings_snapshot(env, "status-accounts.json");
		later.seq = 2;
		later.status.at_ms = 14000;
		source->at(4.5, later);
	}
	SceneSetup setup;
	setup.source = source;
	setup.reduced_motion = reduced;
	return setup;
}
SceneSetup signin_qr(const SceneEnv &env) { return signin_scene(env, false); }
SceneSetup signin_success(const SceneEnv &env) { return signin_scene(env, true); }
SceneSetup signin_success_reduced(const SceneEnv &env) { return signin_scene(env, true, true); }
SceneSetup signin_qr_reduced(const SceneEnv &env) { return signin_scene(env, false, true); }

// ---- Downloads (Task 7): the fixtures' jobs and streams, and a minute of speed history for the focused job ----

// A connected, signed-in snapshot whose jobs (and Stream Installs) come from fixtures; at_ms is when the answer "arrived"
Snapshot downloads_snapshot(const SceneEnv &env, const char *jobs_file, const char *streams_file, int64_t at_ms) {
	Snapshot s = library_snapshot(env, true);
	s.jobs.value = parse(env.read_fixture(jobs_file).c_str());
	s.jobs.at_ms = at_ms;
	if (streams_file) {
		s.streams.value = parse(env.read_fixture(streams_file).c_str());
		s.streams.at_ms = at_ms;
	}
	s.summary = summarize_jobs(s.jobs.value, s.streams.value);
	return s;
}

// A copy of a job object with some members replaced
json::Value changed(const json::Value &object, const std::vector<std::pair<std::string, json::Value>> &changes) {
	std::vector<std::string> keys;
	std::vector<json::Value> values;
	for (size_t i = 0; i < object.size(); i++) {
		keys.push_back(object.key_at(i));
		json::Value v = object.value_at(i);
		for (const auto &c : changes)
			if (c.first == keys.back())
				v = c.second;
		values.push_back(std::move(v));
	}
	return json::Value::make_object(std::move(keys), std::move(values));
}

// The jobs (or the streams) document as it stood `behind` seconds before the fixture's moment: what is running slower or faster by
// a gentle curve (a slow start, ripples, a dip) and with that much less done. behind 0 is the fixture exactly.
json::Value jobs_behind(const json::Value &doc, int behind, int steps, const char *list = "jobs", const char *state = "state", const char *running = "downloading",
                        const char *so_far = "done") {
	std::vector<json::Value> jobs;
	for (const json::Value &job : doc[list].items()) {
		if (behind == 0 || job.str(state) != running) {
			jobs.push_back(job);
			continue;
		}
		const double k = static_cast<double>(steps - 1 - behind);   // 0 at the start of the run
		const double id = static_cast<double>(job.integer("id"));
		const double ramp = std::pow(std::clamp(k / 7.0, 0.0, 1.0), 0.7);
		const double f = std::max(0.05, ramp * (0.80 + 0.17 * std::sin(0.33 * k + id) + 0.07 * std::sin(1.9 * k + id * 2.0)));
		const double speed = job.number("speed") * f;
		const double done = std::max(0.0, job.number(so_far) - job.number("speed") * 0.82 * behind);
		jobs.push_back(changed(job, {{"speed", json::Value::make_integer(static_cast<int64_t>(speed))},
		                              {so_far, json::Value::make_integer(static_cast<int64_t>(done))}}));
	}
	std::vector<std::string> keys;
	std::vector<json::Value> values;
	for (size_t i = 0; i < doc.size(); i++) {
		keys.push_back(doc.key_at(i));
		values.push_back(keys.back() == list ? json::Value::make_array(jobs) : doc.value_at(i));
	}
	return json::Value::make_object(std::move(keys), std::move(values));
}

// The fixtures as the final answer, preceded by `steps` one-second answers: a minute of history for the sparkline, played
// in the first seconds of the run (two frames apart, so no answer is skipped)
SceneSetup downloads_history(const SceneEnv &env, const char *jobs_file, const char *streams_file, bool reduced = false, int steps = 70,
                             const char *space_answer = nullptr, const char *installs_file = nullptr, bool service_answers = false) {
	Snapshot last = downloads_snapshot(env, jobs_file, streams_file, 10000 + (steps - 1) * 1000);
	if (installs_file) {
		// the Install section's items too: the question of Delete downloaded files knows whether the game is installed
		last.installs.value = parse(env.read_fixture(installs_file).c_str());
		last.installs.at_ms = 10000;
		last.installs_answers = 3;
	}
	last.space.value = parse(kSpaceNow);   // debrid-manager: smart space: the line under the status
	last.space.at_ms = 5000;
	const auto at = [&](int k) {
		Snapshot s = last;
		s.seq = static_cast<uint64_t>(k) + 1;
		s.jobs.at_ms = 10000 + k * 1000;
		if (streams_file) {
			s.streams.at_ms = s.jobs.at_ms;
			s.streams.value = jobs_behind(last.streams.value, steps - 1 - k, steps, "streams", "install", "installing", "served");
		}
		s.jobs.value = jobs_behind(last.jobs.value, steps - 1 - k, steps);
		return s;
	};
	auto source = std::make_shared<FixedSource>(at(0));
	for (int k = 1; k < steps; k++)
		source->at(0.034 * k, at(k));
	if (space_answer || service_answers) {
		auto service = std::make_shared<FixtureService>(env.fixtures_dir);
		if (space_answer)
			service->body("space?", space_answer);
		source->respond([service](const Request &request) { return (*service)(request); });
	}
	SceneSetup setup;
	setup.source = source;
	setup.section = SectionId::Downloads;
	setup.reduced_motion = reduced;
	return setup;
}

SceneSetup downloads_active(const SceneEnv &env) { return downloads_history(env, "jobs-active.json", nullptr); }
SceneSetup downloads_mixed(const SceneEnv &env) { return downloads_history(env, "jobs-mixed.json", nullptr); }
// the service answers what a deletion of a job's files would take (core/fixture_service.hpp), so the question can be asked
SceneSetup downloads_mixed_delete(const SceneEnv &env) { return downloads_history(env, "jobs-mixed.json", nullptr, false, 70, nullptr, nullptr, true); }
SceneSetup downloads_mixed_installs(const SceneEnv &env) { return downloads_history(env, "jobs-mixed.json", nullptr, false, 70, nullptr, "installs-ready.json", true); }
// Stream Installs on the Install screen: with what is in the downloads, and one alone
SceneSetup install_streaming(const SceneEnv &env) {
	SceneSetup setup = downloads_history(env, "jobs-active.json", "streams-live.json", false, 70, nullptr, "installs-ready.json", true);
	setup.section = SectionId::Install;
	return setup;
}
SceneSetup install_streaming_one(const SceneEnv &env) {
	SceneSetup setup = downloads_history(env, "jobs-mixed.json", "streams-one.json", false, 70, nullptr, "installs-none.json", true);
	setup.section = SectionId::Install;
	return setup;
}
SceneSetup install_streaming_strip(const SceneEnv &env) {
	SceneSetup setup = downloads_history(env, "jobs-mixed.json", "streams-live.json", false, 70, nullptr, "installs-progress.json", true);
	setup.section = SectionId::Install;
	return setup;
}
SceneSetup downloads_full(const SceneEnv &env) { return downloads_history(env, "jobs-full.json", "streams-mixed.json"); }
SceneSetup downloads_reduced(const SceneEnv &env) { return downloads_history(env, "jobs-active.json", nullptr, true); }
// debrid-manager: smart space. A download that stopped for room, with the other drives the service says would hold it
SceneSetup downloads_space(const SceneEnv &env) { return downloads_history(env, "jobs-full.json", "streams-mixed.json", false, 70, kSpaceShort); }

// A download finishes 1 s in: its toast is on screen at the default frame
SceneSetup downloads_toast(const SceneEnv &env) {
	Snapshot first = downloads_snapshot(env, "jobs-active.json", nullptr, 10000);
	auto source = std::make_shared<FixedSource>(first);
	Snapshot later = first;
	later.seq = 2;
	later.jobs.at_ms = 11000;
	std::vector<json::Value> jobs;
	for (const json::Value &job : first.jobs.value["jobs"].items())
		jobs.push_back(job.integer("id") == 12 ? changed(job, {{"state", json::Value::make_string("done")}, {"complete", json::Value::make_bool(true)},
		                                                         {"speed", json::Value::make_integer(0)}, {"done", json::Value::make_number(job.number("total"))}})
		                                       : job);
	later.jobs.value = json::Value::make_object({"parallel", "connections", "jobs"}, {json::Value::make_integer(2), json::Value::make_integer(4), json::Value::make_array(jobs)});
	later.summary = summarize_jobs(later.jobs.value, later.streams.value);
	source->at(1.0, later);
	SceneSetup setup;
	setup.source = source;
	setup.section = SectionId::Downloads;
	return setup;
}

SceneSetup downloads_empty(const SceneEnv &env) {
	Snapshot s = library_snapshot(env, true);
	SceneSetup setup;
	setup.source = std::make_shared<FixedSource>(s);
	setup.section = SectionId::Downloads;
	return setup;
}

// ---- Install (Task 10b): the fixtures' installs, icons and art, and the drives, from a FixtureService ----

// A connected, signed-in snapshot whose installs come from a fixture; installs_answers is past the first (provisional) answer
SceneSetup install_scene(const SceneEnv &env, const char *fixture, bool reduced = false) {
	Snapshot s = library_snapshot(env, true);
	s.installs.value = parse(env.read_fixture(fixture).c_str());
	s.installs.at_ms = 10000;
	s.installs_answers = 3;
	auto source = std::make_shared<FixedSource>(s);
	auto service = std::make_shared<FixtureService>(env.fixtures_dir);
	source->respond([service](const Request &request) { return (*service)(request); });
	SceneSetup setup;
	setup.source = source;
	setup.section = SectionId::Install;
	setup.reduced_motion = reduced;
	return setup;
}

SceneSetup install_ready(const SceneEnv &env) { return install_scene(env, "installs-ready.json"); }
SceneSetup install_progress(const SceneEnv &env) { return install_scene(env, "installs-progress.json"); }
SceneSetup install_no_smp(const SceneEnv &env) { return install_scene(env, "installs-no-smp.json"); }
// two of the items have their downloaded files being deleted by the service (the user asked): "Deleting..."
SceneSetup install_deleting(const SceneEnv &env) { return install_scene(env, "installs-deleting.json"); }
SceneSetup downloads_deleting(const SceneEnv &env) { return downloads_history(env, "jobs-mixed.json", nullptr, false, 70, nullptr, "installs-deleting.json", true); }

#define DM_SCENES \
	DM_SCENE("startup-connecting", "The mark orbits while the service starts", "", startup_connecting) \
	DM_SCENE("startup-converging", "The service answered: the strands merge into the emblem", "", startup_converging) \
	DM_SCENE("startup-error", "The service did not start: plain-language reason and Try again", "", startup_error) \
	DM_SCENE("startup-no-loader", "No payload loader answers: the sentence alone in the normal text colour (no headline), Getting started (Cross) and Try again (Square)", "", startup_no_loader) \
	DM_SCENE("startup-getting-started", "Getting started opened from the screen: what to run, the two steps and the Payload Manager alternative", "cross,wait20", startup_no_loader) \
	DM_SCENE("startup-reduced", "Starting with Reduce motion on: the mark rests", "", startup_reduced) \
	DM_SCENE("rail-none", "No account: the list on the left holds Downloads, Install and Settings, without a line", "", rail_none) \
	DM_SCENE("rail-one", "One account: the app opens on its library, the list holds that service, the line, and the rest", "", rail_one) \
	DM_SCENE("rail-four", "All four services in the list, with Downloads chosen below the line", "", rail_four) \
	DM_SCENE("accounts-none", "No account: the app opens Settings > Accounts by itself, under Connect a service", "", accounts_none) \
	DM_SCENE("accounts-four", "Settings > Accounts with all four services signed in", "cross,down,down,down", accounts_four) \
	DM_SCENE("shell-downloads-active", "Connected, two active transfers: ring, badge and status summary", "", shell_downloads_active) \
	DM_SCENE("shell-update-failed", "No payload loader to replace an older service: the service stays, the warning in the strip and a toast in full", "", shell_update_failed) \
	DM_SCENE("library-torbox", "TorBox library: two columns of cards, the card with a very long name focused", "cross,down,down,right", library_torbox) \
	DM_SCENE_AT("library-refreshed", "The library refreshed itself and found a download that arrived in the cloud: it is first, the note '1 new in TorBox' slides in, the header reads Updated just now", "", 150, library_refreshed) \
	DM_SCENE_AT("library-stale", "A refresh that failed says nothing on screen: no banner, no toast, and the header quietly reads Updated 3 min ago", "", 150, library_stale) \
	DM_SCENE("atmosphere-focus-left", "The atmosphere with the focus on a card in the left column: the amber light gathers there", "cross,down", library_torbox) \
	DM_SCENE("atmosphere-focus-right", "The same screen with the focus moved to the right column: the light has followed", "cross,down,right", library_torbox) \
	DM_SCENE_AT("atmosphere-focus-travel", "The focus has just moved from the left card to the right one (4 frames in): the bloom is on its way, the card lifts on the same spring", "cross,down,right", 166, library_torbox) \
	DM_SCENE("atmosphere-focus-reduced", "The same with Reduce motion on: the light still sits on the focused card, no breathing, no travel", "cross,down,right", library_torbox_reduced) \
	DM_SCENE_AT("transition-section-out", "Down was pressed on the left menu: the TorBox content fading out and sliding up, nothing of Real-Debrid yet (3 frames into the move)", "down", 153, library_torbox) \
	DM_SCENE_AT("transition-section-mid", "The swap point of the move: the old content is gone and the new one has not come yet, never two texts on top of each other (5 frames in)", "down", 155, library_torbox) \
	DM_SCENE_AT("transition-section-in", "Real-Debrid rising into place and fading in, nothing of TorBox left (7 frames in)", "down", 157, library_torbox) \
	DM_SCENE_AT("transition-panel-mid", "The details panel half open: scaling up from 96% and fading in over the dimmed grid", "cross,down,down,right,cross", 178, library_torbox) \
	DM_SCENE_AT("frametime-overlay", "L3 + R3 held for a second: the frame-time readout top right (average, worst, a missed 16.7 ms flag) over the library", "", 300, frametime_overlay) \
	DM_SCENE("library-details", "TorBox details panel of the long-named entry: Download all, As one ZIP and its files", "cross,down,down,right,cross", library_torbox) \
	DM_SCENE("library-search", "Search with the on-screen keyboard: pkg typed, matches filtered live", "cross,triangle,up,left,cross,down,left,left,cross,left,left,left,cross", library_torbox) \
	DM_SCENE("search-torbox", "Live search for TorBox: what it already has opens with its files", "cross,down,down,right,cross,down", search_torbox) \
	DM_SCENE("search-files", "Cross on a result TorBox already has: its files over the results, as in the library", "cross,down,down,right,cross,down,cross,wait20", search_files) \
	DM_SCENE("search-files-install", "The second package of that list chosen: the library's question, for that file", "cross,down,down,right,cross,down,cross,wait20,down,down,cross,wait10", search_files) \
	DM_SCENE("search-files-many", "More files than fit: the list follows the focus", "cross,down,down,right,cross,down,cross,wait20,down,down,down,down,down,down,down,down,down,down,down,down,down,down,wait10", search_files_many) \
	DM_SCENE("search-files-last", "... down to the last one", "cross,down,down,right,cross,down,cross,wait20,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,down,wait10", search_files_many) \
	DM_SCENE("search-files-one", "A result with one file in it: that file is named", "cross,down,down,right,cross,down,right,cross,wait20", search_files_one) \
	DM_SCENE("search-files-back", "Circle on those files: back on the same result", "cross,down,down,right,cross,down,cross,wait20,circle,wait10", search_files) \
	DM_SCENE("search-files-late", "The files are not listed yet: a toast says where to find them", "cross,down,down,right,cross,down,cross,wait10", search_files_late) \
	DM_SCENE("search-opening", "The result is being added: the card says Opening", "cross,down,down,right,cross,down,cross,wait10", search_opening) \
	DM_SCENE("search-add", "Cross on a result TorBox does not have: only added", "cross,down,down,right,cross,right,right,right,right,cross,down,down,cross,wait4", search_files_late) \
	DM_SCENE("search-alldebrid", "Live search for AllDebrid: no cache checks, a result is added to the account", "cross,down,down,right,cross,down", search_alldebrid) \
	DM_SCENE("search-providers", "Live search: the choice of the service with all four signed in", "cross,right,cross", search_torbox) \
	DM_SCENE("library-alldebrid", "AllDebrid: torrents and saved links, View files of a torrent whose files are asked for", "cross,down,cross", library_alldebrid) \
	DM_SCENE("library-premiumize", "Premiumize: cloud folders as download groups, View files of the Aurora group", "cross,down,cross", library_premiumize) \
	DM_SCENE("library-realdebrid", "Real-Debrid: torrents and history in one library", "cross,right", library_realdebrid) \
	DM_SCENE("library-loading", "A library still loading: skeleton cards", "", library_loading) \
	DM_SCENE("library-paging", "A library that comes by itself, page after page: the end of the 30 cards loaded so far, and the footer 'Loading your library... 30 so far' (no Load more, nothing to focus after the last card)", "cross,down,down,down,down,down,down,down,down,down,down,down,down,down,down", library_paging) \
	DM_SCENE("library-paging-top", "The same library at the top: L2 / R2 Page in the hint bar", "cross", library_paging) \
	DM_SCENE("library-paging-page", "R2 pressed twice: a screenful of rows each time, the cursor keeps its place", "cross,r2,r2", library_paging) \
	DM_SCENE("library-waiting", "A PS4 filter on while pages are still coming and nothing loaded matches yet: skeletons and 'Still loading your library... 30 so far', no button", "cross,up,cross", library_paging) \
	DM_SCENE("library-options-menu", "OPTIONS in the library: Go to top and Refresh library above Settings", "cross,options", library_paging) \
	DM_SCENE("library-error", "Every source failed: the error card with Try again", "cross", library_error) \
	DM_SCENE("library-partial", "One source failed: the cards that did load and a banner", "", library_partial) \
	DM_SCENE("library-confirm", "Download all asks first: files, size, destination folder and free space", "cross,down,down,right,cross,cross", library_torbox) \
	DM_SCENE("library-space", "Start with a selection that does not fit the default folder: 'Not enough space', the drives that hold it (roomiest first, chosen), Choose a folder and Cancel; the header says 'after downloads'", "cross,down,down,right,cross,cross,cross,wait12", library_space_fits) \
	DM_SCENE("shell-space-drive", "The default folder is on an extended drive with a download still to arrive: the strip names the drive and says 'after queue' when 'after downloads' would not fit", "", shell_space_drive) \
	DM_SCENE("library-space-none", "The same when no other drive holds it: how far off the roomiest is, then only Choose a folder and Cancel", "cross,down,down,right,cross,cross,cross,wait12", library_space_none) \
	DM_SCENE("downloads-space", "A download stopped for space: its main action is Choose another drive, which offers the drives that hold it", "cross,down,down,down,down,down,down,down,down,down,cross,wait12", downloads_space) \
	DM_SCENE("library-install", "Install of a pkg file asks first, with what the install does", "cross,down,down,right,cross,down,cross,wait4", library_torbox) \
	DM_SCENE("library-install-panel", "The details of a pack of packages: Install all is the main button, then Download all and As one ZIP", "cross,cross", install_plain) \
	DM_SCENE("library-install-row", "A package in that list: X installs it, triangle downloads it", "cross,cross,down", install_plain) \
	DM_SCENE("library-install-checking", "Install all has just been pressed: the packages are being checked and Install is off", "cross,cross,cross,wait4", install_checking) \
	DM_SCENE("library-install-all", "Three packages, nothing to ask", "cross,cross,cross,wait12", install_plain) \
	DM_SCENE("library-install-questions", "Two questions for each of three packages: the first ones and how many more", "cross,cross,cross,wait12", install_questions) \
	DM_SCENE("library-install-question", "The questions of one package", "cross,cross,down,cross,wait12", install_questions) \
	DM_SCENE("library-install-refused", "None of the packages can be installed: why, Install is off and Cancel is chosen", "cross,cross,cross,wait12", install_refused) \
	DM_SCENE("library-install-no-helper", "The payload loader is not running: what to do, Try again and Download instead", "cross,cross,down,cross,wait8,cross,wait8", install_no_helper) \
	DM_SCENE("library-sort", "The Sort menu (square): six orders, the current one marked", "cross,square,down", library_torbox) \
	DM_SCENE("library-filters", "The quick filters PS5 and PKG on: the list narrows, the count reads N of M entries", "cross,up,right,cross,right,right,cross", library_torbox) \
	DM_SCENE("settings-tabs-rail", "Settings selected on the left menu, R1 pressed twice: the Display page is shown, the tab strip followed, and the hint bar says L1/R1 Switch page", "r1,r1", settings_page) \
	DM_SCENE("settings-tabs-wrap", "In the Accounts page, L1 is pressed: it wraps to the last page, About", "cross,l1", settings_page) \
	DM_SCENE("library-no-tabs", "R1 then L1 in TorBox: nothing changes, the section stays and the hint bar has no L1/R1", "r1,l1", library_torbox) \
	DM_SCENE("settings-accounts-refused", "Settings > Accounts: AllDebrid no longer accepts the sign-in: Sign in again, and Square signs out", "cross,down,down,down", settings_accounts_refused) \
	DM_SCENE("library-refused", "A library whose sign-in is no longer accepted: the card that signs in again", "cross", library_refused) \
	DM_SCENE("settings-accounts", "Settings > Accounts: TorBox signed in with its name, plan and expiry, Real-Debrid signed out, Premiumize not available in this build", "cross,down", settings_accounts) \
	DM_SCENE("settings-signout", "Sign out asks first, with the safe choice focused", "cross,cross", settings_accounts) \
	DM_SCENE("signin-qr", "A provider's sign-in card: the QR code, the user code in mono, the address, the amber scan line and the waiting dots", "cross", signin_qr) \
	DM_SCENE("signin-qr-reduced", "The same card with Reduce motion: no scan line, still dots", "cross", signin_qr_reduced) \
	DM_SCENE("signin-success", "The account came in: the check mark and the burst of amber sparks, mid-burst", "cross,wait20", signin_success) \
	DM_SCENE("signin-qr-alldebrid", "The same card for AllDebrid, the last of the four", "cross,wait2,circle,wait2,down,down,down,cross", signin_qr) \
	DM_SCENE("signin-first-done", "Done on the card of the first account ever: the app opens that service's library", "cross,wait60,cross,wait8", signin_success) \
	DM_SCENE("signin-success-reduced", "The same with Reduce motion: the still check mark, no sparks", "cross,wait20", signin_success_reduced) \
	DM_SCENE("settings-downloads", "Settings > Downloads: the folder, unpack, archives, the two Installing toggles, connections, files at a time and the date format", "cross,up,right,down,down,down,down,down,down", settings_page) \
	DM_SCENE("settings-downloads-no-smp", "Settings > Downloads without ShadowMountPlus: Install automatically says it needs it", "cross,up,right,down,down,down,down,down,down,wait32", settings_downloads_no_smp) \
	DM_SCENE("folder-picker", "The folder picker: drives, breadcrumbs, folders and the files already in this one (dimmed)", "cross,up,right,down,cross", settings_page) \
	DM_SCENE("settings-display", "Settings > Display: Reduce motion", "cross,up,right,right,down", settings_page) \
	DM_SCENE("update-prompt", "A newer version is out when the app starts: the question over the library, Update now focused", "wait10", update_prompt_scene) \
	DM_SCENE("update-prompt-accepted", "Update now in that question: Settings > Service and updates opens on the update's card", "wait10,cross,wait8", update_prompt_scene) \
	DM_SCENE("update-prompt-declined", "Not now in that question: the library, with the pad on the list on the left", "wait10,right,cross,wait8", update_prompt_scene) \
	DM_SCENE("settings-service", "Settings > Service and updates: the app is up to date, then the service's version, port and uptime", "cross,up,right,right,right,down", settings_update_current) \
	DM_SCENE("settings-update-available", "Settings > Service and updates: Debrid Manager 2.1.0 is available, Update now focused", "wait10,circle,wait8,cross,up,right,right,right,down", settings_update_available) \
	DM_SCENE("settings-update-progress", "The title update downloading: the phase in words, 12.0 MB of 28.8 MB and the amber filament", "cross,up,right,right,right,down", settings_update_progress) \
	DM_SCENE("settings-update-ready", "The update is ready: Close Debrid Manager to finish the update", "cross,up,right,right,right,down", settings_update_ready) \
	DM_SCENE("settings-update-failed", "Update now at the start, and the download failed its check: the card says why, and Try again", "wait10,cross,wait12", settings_update_failed) \
	DM_SCENE("settings-about", "Settings > About: the version, What's new and Licences", "cross,up,right,right,right,right,down", settings_page) \
	DM_SCENE("settings-whatsnew", "About > What's new: the release notes in a scrollable panel", "cross,up,right,right,right,right,down,cross", settings_page) \
	DM_SCENE("settings-licences", "About > Licences: the staged notices in a scrollable panel", "cross,up,right,right,right,right,down,down,cross", settings_page) \
	DM_SCENE("library-folder", "The confirmation's Choose folder (square): the folder picker over the download confirmation", "cross,down,down,right,cross,cross,square", library_torbox) \
	DM_SCENE("library-confirm-folder", "A folder chosen in the picker: the confirmation names it as the destination", "cross,down,down,right,cross,cross,square,down,cross,triangle", library_torbox) \
	DM_SCENE("downloads-active", "Downloads with three running transfers: amber filaments, speed, ETA and the 60 s sparkline of the focused one", "cross", downloads_active) \
	DM_SCENE("downloads-mixed", "Downloads: waiting, failed with its error (focused), password needed, done and paused", "cross,down", downloads_mixed) \
	DM_SCENE("downloads-full", "Downloads with every state and the Stream Installs: sweep, unpacking, storage, waiting for parts", "cross,down,down,down", downloads_full) \
	DM_SCENE("downloads-confirm", "Cancel asks first: the actions menu, then the web page's question with the safe choice focused", "cross,square,down,cross", downloads_active) \
	DM_SCENE("downloads-delete-files", "A failed download's menu offers Delete downloaded files beside Remove from list; it asks first with the size, Keep focused", "cross,down,square,down,down,down,cross,wait8", downloads_mixed_delete) \
	DM_SCENE("downloads-delete-installed", "A finished download whose game is installed: Delete downloaded files says the installed game stays on the console", "cross,down,down,down,square,down,down,cross,wait8", downloads_mixed_installs) \
	DM_SCENE("downloads-password", "A job that needs a password: Enter password opens the keyboard", "cross,down,down,cross", downloads_mixed) \
	DM_SCENE("downloads-shimmer-a", "The shimmer of downloads-active at frame 196 (compare with downloads-shimmer-b)", "cross", downloads_active) \
	DM_SCENE("downloads-shimmer-b", "The same scene 12 frames later: the shimmer has moved", "cross,up,down", downloads_active) \
	DM_SCENE("downloads-reduced", "Downloads with Reduce motion on: still filaments, no shimmer", "cross", downloads_reduced) \
	DM_SCENE("downloads-toast", "A download finishes: its toast slides in at the top right", "", downloads_toast) \
	DM_SCENE("downloads-empty", "Nothing downloaded yet: the empty state", "", downloads_empty) \
	DM_SCENE("install-ready", "Install: two columns of cards with icon, kind, version, size and state; Tidal Vault focused", "cross", install_ready) \
	DM_SCENE("install-details-art", "Install details of a game folder: its art dimmed behind the glass panel, Add to library", "cross,cross", install_ready) \
	DM_SCENE("install-details-glass", "Install details with the art settled (zoom done): the panel is frosted art, blurred where it lies behind the glass", "cross,cross,wait14", install_ready) \
	DM_SCENE("install-destination", "Add to library: the drive picker with free space, the last drive preselected", "cross,cross,cross,wait6", install_ready) \
	DM_SCENE("install-progress", "Install running: the queue strip with its filament and Cancel, and the cards' own progress", "cross", install_progress) \
	DM_SCENE("install-streaming", "Stream Installs: the running one with speed and graph on top, those that wait or need an answer first in the grid", "cross", install_streaming) \
	DM_SCENE("install-streaming-stop", "Stop asks first, Keep going focused", "cross,up,cross", install_streaming) \
	DM_SCENE("install-streaming-answer", "The details of one that needs an answer: its questions, Answer, Remove from list", "cross,cross", install_streaming) \
	DM_SCENE("install-streaming-question", "Answer: Install or Don't install", "cross,square", install_streaming) \
	DM_SCENE("install-streaming-failed", "The details of one that failed: the PS5's code and what to do", "cross,down,right,cross", install_streaming) \
	DM_SCENE("install-streaming-end", "The end of the grid: the installed ones", "cross,down,down,down,down,down,down,down,down", install_streaming) \
	DM_SCENE("install-streaming-one", "One Stream Install and nothing else", "cross", install_streaming_one) \
	DM_SCENE("install-streaming-strip", "A Stream Install and an install of a downloaded package at once: both, each with its own Stop or Cancel", "cross", install_streaming_strip) \
	DM_SCENE("install-no-smp", "ShadowMountPlus is missing: the banner, and packages left to the console's installer", "cross", install_no_smp) \
	DM_SCENE("install-cancel-all", "Cancel all in the queue strip asks first: the safe choice (Keep installing) is focused", "cross,up,cross", install_progress) \
	DM_SCENE("install-dismiss", "Remove from list (triangle in the details) asks first and says the files stay", "cross,cross,triangle", install_ready) \
	DM_SCENE("install-delete-files", "Delete downloaded files (square in the details) of a game that is not installed: the size, 'you would need to download it again', Delete in danger, Keep focused", "cross,cross,square", install_ready) \
	DM_SCENE("install-delete-installed", "Delete downloaded files of an installed game: the size, and 'the installed game stays on your console'", "cross,down,down,down,cross,square", install_ready) \
	DM_SCENE("install-deleting", "Two items whose downloaded files the service is deleting: the chip says Deleting..., nothing else can be done with them meanwhile", "", install_deleting) \
	DM_SCENE("downloads-deleting", "A finished download whose downloaded files the service is deleting: the chip says Deleting... and the menu offers nothing meanwhile", "cross,down,down,down", downloads_deleting) \
	DM_SCENE("install-options-menu", "OPTIONS on the Install list: Remove from list and Delete downloaded files for the focused item, Clear installed from list", "cross,options", install_ready) \
	DM_SCENE("install-clear-installed", "Clear installed from list asks first: nothing is deleted, the files stay on the console", "cross,options,down,down,cross", install_ready) \
	DM_SCENE("install-delete-busy", "An item being installed cannot be deleted: Delete downloaded files in the OPTIONS menu answers with a toast and no question", "cross,options,down,cross", install_progress) \
	DM_SCENE("rail-library", "TorBox with the focus on the left menu: the hint bar adds Sort and Search", "", library_torbox) \
	DM_SCENE("rail-search", "Triangle on the left menu of TorBox opens Search: the keyboard is up and the focus is in the content", "triangle", library_torbox) \
	DM_SCENE("rail-search-closed", "Circle closes that Search: the cards have the focus again, as after a Search opened there", "triangle,circle", library_torbox) \
	DM_SCENE("rail-sort", "Square on the left menu of TorBox opens Sort", "square", library_torbox) \
	DM_SCENE("rail-downloads", "Downloads with finished entries, focus on the left menu: the hint bar adds Clear finished", "", downloads_mixed) \
	DM_SCENE("rail-downloads-empty", "Downloads with nothing in it, focus on the left menu: no Clear finished", "triangle", downloads_empty) \
	DM_SCENE("rail-install", "Install, focus on the left menu: the hint bar adds Look again, and Triangle looks", "triangle", install_ready)

const std::vector<Scene> registry = {
#define DM_SCENE(name, description, input, factory) { name, description, input, factory, 0 },
#define DM_SCENE_AT(name, description, input, frames, factory) { name, description, input, factory, frames },
	DM_SCENES
#undef DM_SCENE
#undef DM_SCENE_AT
};

} // namespace

const std::vector<Scene> &scenes()
{
	return registry;
}

const Scene &chosen_scene()
{
	const char *wanted = std::getenv("DM_PREVIEW_SCENE");
	std::string known;
	for (const Scene &scene : registry) {
		if (wanted && std::string(scene.name) == wanted) {
			return scene;
		}
		known += std::string(known.empty() ? "" : ", ") + scene.name;
	}
	throw std::runtime_error(std::string("no scene \"") + (wanted ? wanted : "") + "\" (DM_PREVIEW_SCENE); known: " + known);
}

SceneEnv environment()
{
	SceneEnv env;
	if (const char *port = std::getenv("DM_PREVIEW_DAEMON")) {
		env.daemon_port = std::atoi(port);
	}
	if (const char *dir = std::getenv("DM_PREVIEW_FIXTURES")) {
		env.fixtures_dir = dir;
	}
	return env;
}

std::string SceneEnv::read_fixture(const std::string &name) const
{
	std::ifstream file(fixtures_dir + "/" + name, std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

} // namespace dm::preview
