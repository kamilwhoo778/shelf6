// Debrid Manager - the title's app: the startup screen and the shell around the sections.
//
// The shell draws the landscape backdrop with its fog and the focus-following amber light (a bloom around the focused card, a sheen
// on the surfaces near it: core/light.hpp, kit/light_draw.hpp), the left rail with
// its six sections, the status strip, the hint bar, toasts and the OPTIONS menu. It reads the service through a
// DataSource (the Worker on the console, a scripted snapshot in the Mac preview) and never touches the network.
// Everything inside the content area belongs to the Sections (section.hpp).
#pragma once

#include "app/concept.hpp"
#include "../core/downloads_monitor.hpp"
#include "../core/frame_stats.hpp"
#include "../core/focus_depth.hpp"
#include "../core/image_cache.hpp"
#include "../core/installs.hpp"
#include "../core/light.hpp"
#include "../core/mark_geometry.hpp"
#include "../core/motion.hpp"
#include "../core/pngdecode.hpp"
#include "../core/preferences.hpp"
#include "../core/rail.hpp"
#include "../core/title_update.hpp"
#include "../core/update_prompt.hpp"
#include "../core/version.hpp"
#include "../core/shell_model.hpp"
#include "../core/source.hpp"
#include "atmosphere.hpp"
#include "confirm_panel.hpp"
#include "mark3d.hpp"
#include "section.hpp"
#include "text_viewer.hpp"
#include "ui/motion.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace dm::ui {

// What the program makes on the GPU for the app. Zero or null: the app draws without it.
struct Resources {
	std::uint32_t backdrop_texture = 0; // the landscape, uploaded with Renderer::create_texture
	int backdrop_width = 0;
	int backdrop_height = 0;
	std::uint32_t mark_texture = 0; // the 3D mark's image (Renderer::import_texture of Mark3D::view())
	Mark3D *mark = nullptr;
	// debrid-manager: Polish P1. The atmosphere (landscape, fog, the focus light) drawn by one shader into an image of its own
	// (kit/atmosphere.cpp), and that image as a kit texture. Null or zero: the old landscape picture with soft blobs.
	Atmosphere *atmosphere = nullptr;
	std::uint32_t atmosphere_texture = 0;
	// debrid-manager: Task 8. The title's own folder ("/app0" on the console: the notices and the release notes are read from it) and
	// the file its preferences are kept in (empty: none, as in the Mac preview)
	std::string app_root;
	std::string prefs_path;
	// debrid-manager: Task 10b. Uploads and frees the Install section's pictures (the program's renderer); null: no pictures
	TextureHost *textures = nullptr;
};

class App final : public hui::app::Concept {
public:
	App(hui::app::Context &context, Resources resources, std::shared_ptr<DataSource> source, std::optional<SectionId> first = std::nullopt);
	~App() override;

	const hui::app::ConceptInfo &info() const override;
	void enter() override;
	void update(const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback) override;
	void draw(hui::app::Frame &frame) const override;

	// The OPTIONS menu's "Close" was chosen: the program leaves
	bool close_requested() const { return close_requested_; }
	// debrid-manager: Polish P6. The frame-time readout: the platform reports each frame's real time (not the clamped step the
	// screens animate with); L3 + R3 held for one second show or hide it (off at every start, never saved). The preview shows it
	// directly with scripted frames.
	void note_frame(float ms);
	void show_frame_readout(bool on);
	bool frame_readout() const { return frame_readout_; }
	// Records the Vulkan work that must run ahead of the frame (the 3D mark, the atmosphere); call it from the offscreen callback
	void record_offscreen(VkCommandBuffer cmd, std::uint32_t frame);

	// For tests and scenes
	SectionId current() const { return static_cast<SectionId>(current_); }
	bool content_focused() const { return zone_ == Zone::Content; }
	bool menu_open() const { return menu_.open; }
	bool startup_showing() const { return startup_amount_ > 0.5f; }
	ToastQueue &toasts() { return toasts_; }
	// debrid-manager: Task 8. The colour of the pad's light bar: a quiet slate, amber for a few seconds after an account was
	// signed in
	hui::gfx::Color light_color() const;
	const Preferences &preferences() const { return prefs_; }
	// debrid-manager: Polish P3. What the shell and the sections draw for a panel's glass to blur: queued after the scene and before the
	// glass copy (see debridmanager.cpp). Valid after draw().
	const hui::gfx::DrawList &behind() const { return behind_; }

private:
	struct Menu {
		bool open = false;
		int index = 0;
		Presence amount;     // 0 closed .. 1 open (core/motion.hpp)
		hui::ui::SpringRect pill;
	};
	// One row of the menu: the current section's own entries come first (its menu_actions(), e.g. the library's "Go to top"), then the shell's
	struct MenuItem {
		enum class Kind { Section, Settings, ReduceMotion, Close } kind = Kind::Close;
		int action = 0;   // Section: the index in the section's menu_actions()
	};

	// layout
	static hui::gfx::Rect rail_rect();
	hui::gfx::Rect rail_item_rect(int place) const;   // the item at this place in rail_.items(), from the top
	hui::gfx::Rect current_item_rect() const { return rail_item_rect(std::max(0, rail_.index_of(current()))); }
	static hui::gfx::Rect strip_rect();
	static hui::gfx::Rect content_rect();
	std::vector<MenuItem> menu_items() const;
	hui::gfx::Rect menu_rect() const;
	hui::gfx::Rect menu_row_rect(int index) const;

	// logic
	void update_startup(const hui::InputFrame &input, float dt, hui::ui::Feedback &fb);
	void update_shell(const hui::InputFrame &input, float dt, hui::ui::Feedback &fb);
	void update_menu(const hui::InputFrame &input, hui::ui::Feedback &fb);
	void open_menu(hui::ui::Feedback &fb);
	void show_whats_new_once(hui::ui::Feedback &fb);
	void update_prompt(const hui::InputFrame &input, float dt, hui::ui::Feedback &fb);
	void close_menu(hui::ui::Feedback &fb);
	void switch_section(int index, bool keep_zone, hui::ui::Feedback &fb);
	void update_rail(const hui::InputFrame &input, hui::ui::Feedback &fb);
	void update_effects(float dt);
	bool installs_wanted() const;   // debrid-manager: Task 10b: something on screen shows installs
	// debrid-manager: the focus light. What it is aimed at this frame: the focused item's rectangle (a zero-size box is a point: no
	// bloom) and how much light there is (the rail's is gentler, a dialog or the menu over the screen dims it)
	struct LightAim {
		LightBox box;
		float presence = 1.0f;
	};
	LightAim light_aim() const;
	float light_gain() const;   // the breathing: 0.9 .. 1.1, and 1 under Reduce motion
	bool atmosphere_ready() const;
	AtmosphereParams atmosphere_params() const;

	// drawing
	void draw_backdrop(hui::app::Frame &frame) const;
	void draw_startup(hui::gfx::DrawList &list, float alpha, float under) const;
	void draw_shell(hui::app::Frame &frame, float alpha) const;
	void draw_rail(hui::gfx::DrawList &list, float alpha) const;
	void draw_strip(hui::gfx::DrawList &list, float alpha) const;
	void draw_hints(hui::gfx::DrawList &list, float alpha) const;
	void draw_toasts(hui::gfx::DrawList &list, std::uint32_t glass) const;
	void draw_frame_readout(hui::gfx::DrawList &list) const;
	void draw_menu(hui::gfx::DrawList &list, std::uint32_t glass) const;
	void draw_section(hui::app::Frame &frame, int index, float alpha, float dy, bool live) const;
	void draw_edge_fade(hui::gfx::DrawList &list, const EdgeFade &fade, float dy) const;

	hui::app::Context &context_;
	Resources res_;
	std::shared_ptr<DataSource> source_;
	std::shared_ptr<const Snapshot> snapshot_;
	ResultRouter results_{*source_};   // debrid-manager: Task 6, the one taker of the worker's answers
	Navigation navigation_;
	DownloadsMonitor monitor_;        // debrid-manager: Task 7, the transfers' items, speed history and state changes
	// debrid-manager: Task 8: the title's own preferences, loaded before the sections are made (they read them), and saved
	// when they have settled
	std::string app_root_;
	PreferencesFile prefs_file_;
	PreferencesParse loaded_;
	Preferences prefs_;
	PreferencesKeeper keeper_;
	ServiceTitleUpdater title_updater_{results_, kAppVersion};   // debrid-manager: Task 9. The title's own update, through the service
	inst::InstallsMonitor installs_;        // debrid-manager: Task 10b, what the service lists as installable (parsed once per answer)
	ImageCache images_{results_, res_.textures};   // the Install section's pictures
	InstallActivity install_activity_;   // running and waiting installs, from the same count as the Install section's header
	inst::ReadyWatcher ready_;        // "Ready to install", once per finished download
	uint32_t service_epoch_ = 0;      // the service start the watchers' job numbers belong to (Snapshot::service_epoch)
	uint64_t last_toast_id_ = 0;      // the newest toast whose sound was asked for
	SectionContext section_context_;
	std::vector<std::unique_ptr<Section>> sections_;
	ToastQueue toasts_;
	// debrid-manager: loader help. The Getting started page of the startup screen (no payload loader), and the pad logic that opens it
	StartupScreen startup_screen_;
	TextViewer guide_{section_context_};

	RailModel rail_;                      // which services the list on the left shows, and where the app goes by itself (core/rail.hpp)
	int current_ = 0;
	SectionSwap swap_;                    // debrid-manager: Polish P2. The content of two sections changing places
	int swap_from_ = 0;                   // the section that is leaving while swap_ is active
	mutable hui::gfx::DrawList behind_;   // Polish P3 (see behind())
	mutable hui::gfx::DrawList discard_overlay_, discard_behind_;   // what a leaving section draws above the scene: not shown
	Zone zone_ = Zone::Rail;
	Menu menu_;
	bool close_requested_ = false;
	bool resumed_ = false;   // a frame took seconds: the title was away and is back in front (note_frame)
	FrameStats frame_stats_;
	HoldToggle frame_hold_;
	bool frame_readout_ = false;
	bool reduced_ = false;
	bool started_ = false;

	float time_ = 0.0f;      // seconds since the app opened
	float fx_time_ = 0.0f;   // the same, but stopped under Reduce motion: fog, drift, shimmer
	bool startup_active_ = true;
	float rail_wait_ = 0.0f;       // seconds the startup screen has waited for the first status, connected
	float startup_amount_ = 1.0f;  // 1: the startup screen, 0: the shell
	float failed_amount_ = 0.0f;   // 1 while the service did not start
	float shell_in_ = 0.0f;        // the shell's entrance, 0..1
	mark::MarkAnim anim_;
	std::string last_warning_;
	std::string last_error_toast_;

	hui::ui::SpringRect pill_;
	int pill_services_ = 0, pill_section_ = -1;   // the list and the section the pill was last placed for
	FocusDepth rail_depth_{kSectionCount}; // the rail items' focus depth (core/focus_depth.hpp)
	hui::tween::Spring ring_, install_ring_;   // the value of the ring at Downloads and at Install
	float ring_phase_ = 0.0f;      // how far the ring's shimmer has travelled, in radians (Task 7)
	float rail_focus_ = 1.0f;      // 1: the rail has the pad, 0: the content has it
	FocusLight light_;             // where the amber light is, on the spring of a card's lift (core/light.hpp)
	float tab_pulse_ = 0.0f;
	hui::ui::Pulse try_pulse_;
	hui::ui::Pulse guide_pulse_;   // the Getting started button, pressed
	float celebrate_ = 0.0f;       // seconds the light bar stays amber after an account was signed in (Task 8)
	bool title_update_asked_ = false;  // the check for a newer version was made at this start
	UpdatePrompt update_prompt_;       // "Debrid Manager 2.1.0 is available": the question it brings up (core/update_prompt.hpp)
	Presence update_prompt_amount_;
	Confirm update_question_;          // its words, kept while the panel fades out
	bool whats_new_pending_ = false;   // debrid-manager: Task 9. This run is the first of a newer title version: What's new opens once
};

} // namespace dm::ui
