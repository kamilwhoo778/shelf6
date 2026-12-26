/*
 * Debrid Manager - its program, made from the PS5 Vulkan Template's UI starter.
 *
 * The title is the full-screen front end of the Debrid Manager service. The kit (ps5/ui/kit.hpp) draws it:
 * its renderer, fonts, sounds, rumble and light bar; the screens are this title's own (kit/app.cpp: the
 * startup screen and the shell, kit/sections.cpp: the rail's sections, kit/mark3d.cpp: the lit 3D mark).
 * The service's data comes from a worker thread over loopback HTTP (core/). There is no screen switcher and
 * no hold-to-leave: the OPTIONS menu closes the title, as does the PS button.
 *
 * Copyright (C) 2026 Mihawk
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "kit.hpp"

class VulkanExample : public ps5ui::KitExample
{
public:
	// What the screens receive: the fonts, the sample content, the live numbers they may show and the
	// settings they may change (Reduce motion is one)
	hui::Settings choices;
	hui::app::Telemetry telemetry;
	std::unique_ptr<hui::app::Context> context;
	// debrid-manager: Task 10b. The Install section's pictures are uploaded and freed through the kit's renderer. Declared before the
	// app, which is destroyed first.
	struct RendererTextures final : dm::TextureHost
	{
		ps5ui::Kit *kit = nullptr;
		std::uint32_t create(int width, int height, const std::uint8_t *rgba) override
		{
			return kit ? kit->renderer.create_texture(width, height, rgba) : 0;
		}
		void destroy(std::uint32_t texture) override
		{
			if (kit) {
				kit->renderer.destroy_texture(texture);
			}
		}
	} textures;
	std::unique_ptr<dm::ui::App> app;
	dm::ui::Mark3D mark;
	dm::ui::Atmosphere atmosphere;   // debrid-manager: Polish P1: the landscape, fog and focus light, one shader
	std::vector<std::uint8_t> atmosphere_pixels;
	hui::app::Frame frame;
	hui::ui::Feedback feedback;
	dm::CueGate cueGate;   // debrid-manager: Polish P5: one cue per frame, and no machine-gun (core/cue_gate.hpp)
	double fpsSeconds{ 0.0 };
	int fpsFrames{ 0 };

	VulkanExample() : KitExample()
	{
		title = "Debrid Manager";
		name = "debridmanager";
		// The kit draws the whole screen and owns the pad
		settings.overlay = false;
		ps5.ownOverlay = true;
		defaultClearColor = { { 0.0f, 0.0f, 0.0f, 1.0f } };
	}

	// The landscape the shell draws under everything: a PNG in the title's assets, decoded here (core/pngdecode.cpp)
	// and uploaded as a texture. Without it the shell still draws, on graphite.
	std::uint32_t loadBackdrop(int &width, int &height)
	{
		atmosphere_pixels.clear();
		std::string root = kit.assets;
		const size_t slash = root.rfind("/hui");
		if (slash != std::string::npos) {
			root.resize(slash);
		}
		const std::vector<uint8_t> file = dm::read_file(root + "/dm/app-backdrop.png");
		dm::Image image;
		std::string error;
		if (file.empty() || !dm::decode_png(file.data(), file.size(), image, &error)) {
			std::fprintf(stderr, "[Debrid Manager] no backdrop (%s)\n", file.empty() ? "file missing" : error.c_str());
			return 0;
		}
		width = image.width;
		height = image.height;
		// debrid-manager: Polish P1. The atmosphere shader samples its own copy of the landscape
		atmosphere_pixels = image.rgba;
		return kit.renderer.create_texture(image.width, image.height, image.rgba.data());
	}

	void prepare() override
	{
		VulkanExampleBase::prepare();
#if defined(DM_PREVIEW)
		// debrid-manager: no sound on the Mac, and no music decoded for nothing
		ps5ui::Kit::Options options;
		options.sound = false;
		options.music = false;
		prepareKit(options);
#else
		prepareKit();
#endif
		context = std::make_unique<hui::app::Context>(hui::app::Context{ kit.fonts, kit.catalog, telemetry, choices });

		dm::ui::Resources resources;
		textures.kit = &kit;
		resources.textures = &textures;
		resources.backdrop_texture = loadBackdrop(resources.backdrop_width, resources.backdrop_height);
		// debrid-manager: Task 8. The title's own folder (the notices and the release notes are read from it) and its preferences
		// file: dm::kPreferencesPath, /data/debrid-manager-title/preferences.json, outside the install folder that a title update
		// replaces, and never the service's /data/debrid-manager. The Mac preview keeps them under its run folder instead
		// (tools/preview.sh clears it before every run, so a picture is the same every time).
		{
			std::string assets = kit.assets;   // <app root>/assets/hui
			const size_t hui = assets.rfind("/assets/hui");
			resources.app_root = hui != std::string::npos ? assets.substr(0, hui) : std::string("/app0");
#if defined(DM_PREVIEW)
			resources.prefs_path = resources.app_root + "/title-data/preferences.json";
#else
			resources.prefs_path = dm::kPreferencesPath;
#endif
		}
		if (!atmosphere_pixels.empty() &&
		    atmosphere.init(physicalDevice, device, queue, vulkanDevice->queueFamilyIndices.graphics, pipelineCache, atmosphere_pixels.data(),
		                    resources.backdrop_width, resources.backdrop_height)) {
			resources.atmosphere = &atmosphere;
			resources.atmosphere_texture = kit.renderer.import_texture(atmosphere.view());
		}
		atmosphere_pixels = std::vector<std::uint8_t>();   // the shader has its copy on the GPU
		if (mark.init(physicalDevice, device, pipelineCache, maxConcurrentFrames)) {
			resources.mark = &mark;
			resources.mark_texture = kit.renderer.import_texture(mark.view());
		}

		std::shared_ptr<dm::DataSource> source;
		std::optional<dm::SectionId> first;   // not set: the app chooses (core/rail.hpp)
#if defined(DM_PREVIEW)
		// debrid-manager: the Mac preview feeds the shell a scripted Snapshot (preview/scenes.cpp)
		const dm::preview::SceneSetup setup = dm::preview::chosen_scene().make(dm::preview::environment());
		source = setup.source;
		first = setup.section;
		choices.reduced_motion = setup.reduced_motion;
#else
		source = std::make_shared<dm::WorkerSource>();
#endif
		app = std::make_unique<dm::ui::App>(*context, resources, source, first);
		app->enter();
#if defined(DM_PREVIEW)
		app->show_frame_readout(setup.frame_readout);
#endif
		kit.apply(choices);
		feedback.play(hui::audio::Cue::welcome);
		prepared = true;
	}

	void updateTelemetry()
	{
		if (benchmark.active) {
			// A test run's pictures must not depend on the console's timing
			telemetry.push(16.7f);
			telemetry.fps = 59.9f;
			telemetry.average_ms = 16.7f;
		} else {
			telemetry.push(frameTimer * 1000.0f);
			fpsSeconds += frameTimer;
			fpsFrames++;
			if (fpsSeconds >= 0.5) {
				telemetry.fps = (float)(fpsFrames / fpsSeconds);
				telemetry.average_ms = (float)(fpsSeconds * 1000.0 / fpsFrames);
				fpsSeconds = 0.0;
				fpsFrames = 0;
			}
			telemetry.voices = kit.mixer.active_voices();
			app->note_frame(frameTimer * 1000.0f);   // debrid-manager: Polish P6: the L3 + R3 readout
		}
		telemetry.draw_calls = kit.renderer.last_draw_calls();
		telemetry.instances = kit.renderer.last_instances();
	}

	void render() override
	{
		if (!prepared) {
			return;
		}
		prepareFrame();
		const float dt = std::min(frameTimer, 0.05f);
		// A test run ignores the pad: the screen shows its entrance and rests
		hui::InputFrame input = kit.input();
		if (ps5.frameBudget) {
			input = hui::InputFrame{};
			input.connected = true;
#if defined(DM_PREVIEW)
			// debrid-manager: DM_PREVIEW_INPUT's scripted presses (preview/script.cpp)
			input = dm::preview::input_at(ps5.framesDrawn);
#endif
		}
		updateTelemetry();
#if defined(DM_PREVIEW)
		if (app->frame_readout()) {
			// a steady 60 fps with one slow frame now and then, so the picture shows the readout and its flag
			app->note_frame(ps5.framesDrawn % 97 == 5 ? 21.4f : 16.7f);
		}
#endif
		app->update(input, dt, feedback);
		// OPTIONS, Close: the app asks to leave. Nothing else does (CIRCLE goes back inside the app).
		if (app->close_requested()) {
			quit = true;
		}
		if (context->settings_changed) {
			context->settings_changed = false;
			kit.apply(choices);
		}
		dm::ui::gate_cues(cueGate, feedback, dt);   // debrid-manager: Polish P5
		kit.play(feedback, app->info().sounds, choices.haptics);
		feedback.clear();
		if (choices.light_bar) {
			kit.light_bar(app->light_color());   // debrid-manager: Task 8: slate, amber for a few seconds after an account was signed in
		}
		kit.tick(dt);

		// backdrop, scene, [the glass copy], overlay, post: the order a screen is drawn in
		frame.reset();
		frame.glass_texture = kit.renderer.glass_texture();
		app->draw(frame);
		kit.renderer.begin();
		kit.renderer.backdrop(frame.backdrop);
		kit.renderer.draw(frame.scene);
		if (!app->behind().empty()) {
			kit.renderer.draw(app->behind());   // debrid-manager: Polish P3: full-screen art that a panel's glass blurs
		}
		if (frame.glass) {
			kit.renderer.glass();
		}
		kit.renderer.draw(frame.overlay);
		kit.renderer.backdrop(frame.post);
		// the 3D mark's and the atmosphere's passes run ahead of the kit's own
		buildKitCommandBuffer(nullptr, [this](VkCommandBuffer cmd) { app->record_offscreen(cmd, currentBuffer); });
		submitFrame();
	}

	~VulkanExample() override
	{
		if (device) {
			vkDeviceWaitIdle(device);
		}
		mark.release();
		atmosphere.release();
	}
};

VULKAN_EXAMPLE_MAIN()
