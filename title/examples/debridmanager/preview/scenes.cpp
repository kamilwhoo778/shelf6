/*
 * Debrid Manager - the Mac preview's scenes.
 *
 * Adding a scene is one line in DM_SCENES below: DM_SCENE(name, description, factory). The factory gets the
 * kit's context (fonts, settings) and a SceneEnv (the fake service's port, the fixtures folder) and returns
 * the kit Concept to draw; a scene that lives in its own file declares its factory above the list. Then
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

#include "kit.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace dm::preview {

namespace {

using hui::app::Concept;
using hui::app::Context;

#define DM_SCENES \
	DM_SCENE("kit-settings", "The kit's settings design, as generated (the starting point)", \
		[](Context &context, const SceneEnv &) -> std::unique_ptr<Concept> { return ps5ui::make_screen(context); })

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
