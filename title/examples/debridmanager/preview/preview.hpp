/*
 * Debrid Manager - the Mac preview: which screen to draw, what data it gets, what the pad does.
 *
 * Only the macOS preview build (title/tools/preview.sh, CMake option DM_PREVIEW) compiles this folder; the
 * console build has none of it. The preview program reads these environment variables (preview.sh sets them; DM_PREVIEW_OUT is the PNG path):
 *
 *   DM_PREVIEW_SCENE     the scene to draw (scenes.cpp lists them)
 *   DM_PREVIEW_INPUT     scripted pad presses, "down,down,cross": one every 6 frames, from frame 30
 *   DM_PREVIEW_DAEMON    the port of the fake service (title/tests/fake_daemon.py), when preview.sh started one
 *   DM_PREVIEW_FIXTURES  the folder of fixture JSON (title/tests/fixtures)
 *
 * Copyright (C) 2026 JohninNL
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "core/input.hpp"
#include "../core/shell_model.hpp"
#include "../core/source.hpp"

#include <cstdint>
#include <optional>
#include <memory>
#include <string>
#include <vector>

namespace dm::preview {

// What a scene may draw its data from. A scene either talks to the fake service on 127.0.0.1:daemon_port
// (0 when preview.sh started none: run it with --daemon) or reads fixture JSON from fixtures_dir.
struct SceneEnv {
	int daemon_port = 0;
	std::string fixtures_dir;
	// The text of fixtures_dir/<name>, or an empty string when there is no such file
	std::string read_fixture(const std::string &name) const;
};

// What a scene sets up: the data the shell reads (a scripted Snapshot, so nothing needs a live service),
// the section it opens on, and the Reduce motion setting
struct SceneSetup {
	std::shared_ptr<dm::DataSource> source;
	std::optional<dm::SectionId> section;   // what is on screen; not set: the app chooses, as on the console
	bool reduced_motion = false;
	bool frame_readout = false;   // Polish P6: the frame-time readout is shown
};

struct Scene {
	const char *name;        // what DM_PREVIEW_SCENE and preview.sh take
	const char *description; // one line, for `preview.sh --list`
	const char *input;       // the scene's own pad script, as DM_PREVIEW_INPUT takes it ("" for none); preview.sh plays it by default
	SceneSetup (*make)(const SceneEnv &);
	int frames;              // the frame preview.sh writes by default (DM_SCENE_AT: a scene that must land mid-motion), 0: it decides
};

// The registered scenes (scenes.cpp)
const std::vector<Scene> &scenes();
// The scene DM_PREVIEW_SCENE names; throws std::runtime_error, listing the known names, when there is none
const Scene &chosen_scene();
SceneEnv environment();

// The scripted pad: the input frame for frame number `frame` (0 is the first frame drawn). Idle (but
// connected) when no press falls on it.
hui::InputFrame input_at(uint32_t frame);

// Writes an RGB picture (width x height, 3 bytes a pixel) as an opaque RGBA PNG; false when the file cannot be written
bool write_png(const char *path, const uint8_t *rgb, uint32_t width, uint32_t height);

} // namespace dm::preview
