/*
 * Debrid Manager - the Mac preview's scenes.
 *
 * Adding a scene is one line in DM_SCENES below: DM_SCENE(name, description, factory). The factory gets a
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

#include <cstdlib>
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

SceneSetup with(Snapshot first, SectionId section = SectionId::TorBox) {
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

SceneSetup startup_error(const SceneEnv &) {
	Snapshot s;
	s.seq = 1;
	s.daemon.state = DaemonState::Failed;
	s.daemon.reason = "No payload loader is running (port 9021). Start one, then reopen Debrid Manager.";
	return with(s);
}

SceneSetup startup_reduced(const SceneEnv &) {
	SceneSetup setup = with(waiting());
	setup.reduced_motion = true;
	return setup;
}

SceneSetup shell_empty(const SceneEnv &) { return with(connected()); }

SceneSetup shell_downloads_active(const SceneEnv &) {
	Snapshot s = connected();
	s.status.value = parse(
	    "{\"ok\":true,\"default_folder\":\"/data/debrid-manager/downloads\",\"providers\":{"
	    "\"torbox\":{\"title\":\"TorBox\",\"logged_in\":true},"
	    "\"realdebrid\":{\"title\":\"Real-Debrid\",\"logged_in\":false},"
	    "\"premiumize\":{\"title\":\"Premiumize\",\"logged_in\":true}}}");
	s.jobs.value = parse(
	    "{\"parallel\":2,\"connections\":4,\"jobs\":["
	    "{\"id\":1,\"kind\":\"url\",\"state\":\"downloading\",\"name\":\"Gravity.Rush.2.PS4.PKG\",\"total\":16106127360,\"done\":7247757312,\"speed\":36700160},"
	    "{\"id\":2,\"kind\":\"url\",\"state\":\"downloading\",\"name\":\"Astro.Bot.update.pkg\",\"total\":2147483648,\"done\":429496730,\"speed\":12582912},"
	    "{\"id\":3,\"kind\":\"url\",\"state\":\"done\",\"name\":\"Returnal.v1.04.pkg\",\"total\":8589934592,\"done\":8589934592,\"speed\":0}]}");
	s.summary.total = 3;
	s.summary.active = 2;
	s.summary.speed = 36700160 + 12582912;
	return with(s, SectionId::Downloads);
}

SceneSetup shell_update_failed(const SceneEnv &) {
	Snapshot s = connected();
	s.daemon.warning = "The Debrid Manager service could not be updated; the older version keeps running.";
	return with(s);
}

#define DM_SCENES \
	DM_SCENE("startup-connecting", "The mark orbits while the service starts", startup_connecting) \
	DM_SCENE("startup-converging", "The service answered: the strands merge into the emblem", startup_converging) \
	DM_SCENE("startup-error", "The service did not start: plain-language reason and Try again", startup_error) \
	DM_SCENE("startup-reduced", "Starting with Reduce motion on: the mark rests", startup_reduced) \
	DM_SCENE("shell-empty", "Connected, nothing signed in: the shell on its first section", shell_empty) \
	DM_SCENE("shell-downloads-active", "Connected, two active transfers: ring, badge and status summary", shell_downloads_active) \
	DM_SCENE("shell-update-failed", "A replacement failed and the older service stays: warning in the strip and a toast", shell_update_failed)

const std::vector<Scene> registry = {
#define DM_SCENE(name, description, factory) { name, description, factory },
	DM_SCENES
#undef DM_SCENE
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
