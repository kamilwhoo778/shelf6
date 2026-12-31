#include "../core/i18n.hpp"
#include "browse_section.hpp"

#include "../core/browse_store.hpp"
#include "../core/grid_nav.hpp"
#include "core/held_step.hpp"
#include "depth.hpp"
#include "icons.hpp"
#include "item_panel.hpp"
#include "theme.hpp"
#include "text_viewer.hpp"
#include "ui/components/keyboard.hpp"
#include "ui_util.hpp"
#include "../../../external/tinygltf/stb_image.h"

#include <array>
#include <unordered_set>

namespace dm::ui {
namespace {
using hui::Action;
using hui::Direction;
using hui::audio::Cue;
using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;
using hui::ui::Button;
using hui::ui::Hint;
using hui::ui::Painter;
using hui::ui::text;
using lib::Provider;
using namespace util;

constexpr int cols = 6, page_size = cols * 2;
constexpr int platform_count = static_cast<int>(browse::platforms.size());
constexpr Rect platform_tab(int i) { return {470.0f + i * 102, 147, 98, 42}; }
constexpr GridMetrics grid{cols, 310, 22};
constexpr Rect keyboard{456, 448, 1368, 484};
constexpr const char *sorts[] = {"Title A–Z", "Newest", "Top rated", "Watch list"};

std::string join(std::initializer_list<std::string> parts) {
	std::string out;
	for (const auto &part : parts) {
		if (part.empty()) continue;
		if (!out.empty()) out += "  ·  ";
		out += part;
	}
	return out;
}

Image decode_cover(const std::string &bytes) {
	const auto *data = reinterpret_cast<const unsigned char *>(bytes.data());
	const int len = static_cast<int>(bytes.size());
	int w, h, channels;
	const bool jpeg = len >= 2 && data[0] == 0xff && data[1] == 0xd8;
	const bool png = len >= 8 && bytes.starts_with("\x89PNG\r\n\x1a\n");
	if ((!jpeg && !png) || !stbi_info_from_memory(data, len, &w, &h, &channels) ||
	    !browse::cover_dimensions(w, h)) return {};
	auto *pixels = stbi_load_from_memory(data, len, &w, &h, &channels, 4);
	if (!pixels) return {};
	Image out{w, h, {pixels, pixels + w * h * 4}};
	stbi_image_free(pixels);
	return out;
}

Image cover_image(const std::string &dir, const std::string &id, int port, bool *saved = nullptr) {
	const auto path = browse::poster_path(dir, id);
	std::string bytes;
	if (read_whole_file(path, bytes, 4 << 20)) {
		auto image = decode_cover(bytes);
		if (!image.rgba.empty()) {
			if (saved) *saved = true;
			return image;
		}
	}
	const bool gfs = id.starts_with("https://");
	auto response = http_request(port, gfs ? "POST" : "GET", gfs ? "/api/browse/poster" : "/api/browse/cover?" + id,
	                             gfs ? browse::poster_request(id) : "", HttpOptions{kConnectTimeoutMs, 12000, 4 << 20});
	if (!response.ok()) return {};
	auto image = decode_cover(response.body);
	if (!image.rgba.empty()) {
		const auto error = write_file_atomic(path, response.body, false);
		if (saved) *saved = error.empty();
	}
	return image;
}

enum class Layer { Grid, Keyboard, Menu, Details };

class BrowseSection final : public Section {
public:
	BrowseSection(SectionContext &context, std::shared_ptr<LibraryShared> library)
	    : ctx(context), shared(std::move(library)), panel(ctx, shared->hub, true), viewer(ctx),
	      dir(ctx.prefs_path.substr(0, ctx.prefs_path.rfind('/')) + "/browse") {
		keys.style.theme = keyboard_theme(ctx.theme);
		keys.style.bindings = hui::ui::KeyboardBindings::standard();
		keys.style.panel = false;
		keys.style.exits.up = false;
		keys.style.max_length = 48;
		keys.style.entrance_step = 0;
		keys.set_bounds({keyboard.cx() - 520, keyboard.y + 104, 1040, 364});
		keys.on_text = [this](std::string_view s) { edit += s; };
		keys.on_backspace = [this] { pop_character(edit); };
	}
	SectionId id() const override { return SectionId::Browse; }
	bool focusable() const override { return true; }
	Tabs tabs() const override { return {platform_count, static_cast<int>(platform), "Platform"}; }
	void goto_tab(int index, hui::ui::Feedback &fb) override {
		if (dialog_open() || index < 0 || index >= platform_count || index == tabs().index) return;
		platform = static_cast<browse::Platform>(index);
		update_platform();
		rebuild(false);
		fb.play(Cue::tab);
	}
	bool wants_rail() const override { return rail; }
	bool dialog_open() const override { return layer != Layer::Grid || panel.visible() || viewer.visible(); }
	Rect focus_rect() const override { return focus; }
	std::span<const Hint> hints(bool) const override { return viewer.visible() ? viewer.hints() : panel.visible() ? panel.hints() : std::span<const Hint>(tips); }

	void enter() override {
		active = true;
		shared->hub.reload_settings();
		if (ctx.navigation.enable_browse) {
			platform = browse::default_platform;
			control = 0;
			in_grid = false;
		}
		if (ctx.navigation.enable_browse || !loaded) start_load(ctx.navigation.enable_browse);
		else if (steady_ms() - checked_at > 300000 && !checking()) restart_checks();
	}
	void leave() override {
		active = false;
		close_details();
	}
	bool back() override {
		if (viewer.visible()) return viewer.back();
		if (panel.visible()) return panel.back();
		if (layer == Layer::Grid) return false;
		close_details();
		return true;
	}
	void watch(const Snapshot &) override;
	void update(const SectionFrame &) override;
	void draw(const SectionDraw &) const override;

	RailFacts rail_facts() const override {
		RailFacts facts;
		facts.search_screen = !dialog_open();
		facts.search_busy = loading.valid();
		return facts;
	}
	RailResult run_rail_action(RailAction action, hui::ui::Feedback &fb) override {
		if (action == RailAction::Search) {
			open_keyboard(fb);
			return RailResult::NeedsFocus;
		}
		if (action == RailAction::Refresh && !loading.valid()) {
			start_load(true);
			fb.play(Cue::select);
			return RailResult::Done;
		}
		return RailResult::None;
	}
	std::vector<std::string> menu_actions() const override {
		if (dialog_open()) return {};
		if (available && torrents) return {"Go to top", "Check cache again"};
		return {"Go to top"};
	}
	void run_menu_action(int i, hui::ui::Feedback &) override {
		if (!i) { cell = 0; in_grid = count() > 0; }
		else if (!checking()) restart_checks();
		else ctx.toasts.push("Cache checks are already running.", ToastKind::Info);
	}

private:
	SectionContext &ctx;
	std::shared_ptr<LibraryShared> shared;
	ItemPanel panel;
	TextViewer viewer;
	std::string dir, error;
	bool active = false, loaded = false, rail = false, dirty = false;
	browse::Catalog rows;
	std::vector<browse::Game> games;
	std::vector<Provider> accounts, choices;
	size_t torrents = 0;
	int connected = 0;
	std::map<std::string, browse::WebDownload> web_jobs;
	uint32_t account_epoch = 0;
	std::map<std::string, int> web_cache;
	std::string web_focus;
	uint32_t web_epoch = 0;
	int64_t web_due = 0;
	bool web_busy = false;
	std::future<browse::Loaded> loading;
	browse::Posters posters;
	std::map<std::string, int> hosted_posters;
	browse::Checks tb{browse::torbox}, pm{browse::premiumize};
	int available = 0, required = 0;
	uint32_t epoch = 0;
	int64_t checked_at = 0;
	browse::Platform platform = browse::default_platform;
	browse::PlatformInfo platform_info;
	std::string genre, query, edit;
	int sort = 0, cell = 0, control = 0, menu = 0;
	bool in_grid = false;
	Layer layer = Layer::Grid;
	std::vector<std::string> options;
	std::vector<int> masks;
	hui::ui::Keyboard keys;
	hui::HeldStep pages;
	std::vector<Hint> tips;
	FocusDepth cards{page_size}, controls{5}, tabs_depth{platform_count};
	Rect focus{};
	std::array<Picture, page_size> covers{};
	enum DetailRow { Version, Part, Service, Submit };
	int release = 0, source = 0, detail_row = Version;
	size_t part = 0;
	std::string opening, ready;
	std::unordered_set<std::string> pending;

	int first() const { return cell / page_size * page_size; }
	int count() const { return static_cast<int>(games.size()); }
	bool checking() const { return tb.busy(torrents) || pm.busy(torrents); }
	const browse::Release &selected(int variant = 0) const { return rows[games[cell].releases[variant]]; }
	const std::string &current_url() const {
		const auto &r = selected(release);
		return r.gfs() ? r.links[part] : r.hash;
	}
	bool cached() const { return !choices.empty() && (selected(release).cached & browse::bit(choices[source])); }
	void start_load(bool refresh);
	void restart_checks();
	void update_platform();
	std::string watch_key(const browse::Release &r) const {
		return std::to_string(static_cast<int>(platform)) + ":" + (r.id.empty() ? r.key() : r.id);
	}
	void rebuild(bool keep);
	void close_details();
	void choose_source();
	void launch(const SectionFrame &);
	void hoster_action(Provider p);
	void check_web_link();
	void poll_web(const browse::Release &r);
	const char *action_label() const;
	void release_filters();
	void open_keyboard(hui::ui::Feedback &);
	void input_grid(const SectionFrame &);
	void input_menu(const SectionFrame &);
	void input_details(const SectionFrame &);
	void build_hints();
	Rect button(int i) const;
	Rect card(int i) const { return {466.0f + i % cols * 228, 269.0f + i / cols * grid.pitch(), 208, 310}; }
	void draw_grid(const SectionDraw &) const;
	void draw_details(const SectionDraw &) const;
	void draw_menu(const SectionDraw &) const;
	void poster(DrawList &, Rect, const browse::Release &, Picture, float dim = 0) const;
};

void BrowseSection::start_load(bool refresh) {
	if (loading.valid()) return;
	const int port = ctx.source.snapshot()->daemon.port;
	loading = std::async(std::launch::async, browse::load, dir, port, refresh);
}

void BrowseSection::restart_checks() {
	web_cache.clear();
	web_focus.clear();
	++web_epoch;
	for (auto &row : rows) {
		row.cached = row.checked = 0;
		for (auto &files : row.files) files.clear();
	}
	tb.reset(available & browse::torbox);
	pm.reset(available & browse::premiumize);
	checked_at = steady_ms();
	dirty = true;
}

void BrowseSection::watch(const Snapshot &s) {
	if (!ctx.prefs.browse_enabled) {
		if (loading.valid() && loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
			(void)loading.get();
		if (loaded) {
			loaded = false;
			games.clear();
			rows.clear();
			torrents = 0;
			update_platform();
			posters.reset({});
			hosted_posters.clear();
			restart_checks();
		}
		return;
	}
	if ((active || loaded || loading.valid()) && s.status.has() && s.status.value["providers"].is_object()) {
		std::vector<Provider> now;
		for (int i = 0; i < lib::kProviderCount; ++i) {
			const auto p = static_cast<Provider>(i);
			if (provider_signed_in(s, lib::section_of(p)) && !provider_refused(s, lib::section_of(p))) now.push_back(p);
		}
		if (accounts != now || epoch != s.service_epoch) {
			close_details();
			accounts = std::move(now);
			web_jobs.clear();
			++account_epoch;
			epoch = s.service_epoch;
			connected = available = 0;
			for (auto p : accounts) {
				available |= browse::bit(p);
				connected |= browse::service_bit(p);
			}
			release_filters();
			if (std::find(masks.begin(), masks.end(), required) == masks.end()) required = 0;
			update_platform();
			restart_checks();
		}
	}
	// A refresh does not replace the release under an open picker or its confirmation.
	if (!dialog_open() && loading.valid() && loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
		auto result = loading.get();
		loaded = true;
		error = result.error;
		if (!result.rows.empty()) {
			rows = std::move(result.rows);
			torrents = result.torrents;
			posters.reset(std::move(result.missing));
			hosted_posters = std::move(result.hosted_posters);
			games.clear();
			update_platform();
			restart_checks();
		}
		if (!error.empty() && active) ctx.toasts.push(error, ToastKind::Error, 5);
	}
	if (s.connected() && !rows.empty() && (!loading.valid() || dialog_open())) {
		const bool a = tb.step(rows, s.daemon.port, torrents, dir);
		const bool b = pm.step(rows, s.daemon.port, torrents, dir);
		if ((a || b) && required && required < browse::gfs_only) dirty = true;
		if ((a || b) && !dirty) {
			for (auto &game : games) {
				game.cached = 0;
				for (auto i : game.releases) game.cached |= rows[i].cached;
			}
		}
	}
	if (dirty && !dialog_open()) rebuild(true);
	if (!posters.remaining()) return;

	// watch() runs even in other sections. Never send the whole poster catalog to the GPU.
	auto visible = [this](const auto &eligible) -> std::string {
		if (!active || !count()) return {};
		const auto &focus_id = selected(layer == Layer::Details ? release : 0).cover;
		if (eligible(focus_id)) return focus_id;
		for (int i = first(); i < std::min(first() + page_size, count()); ++i) {
			const auto &id = rows[games[i].releases.front()].cover;
			if (eligible(id)) return id;
		}
		return {};
	};
	posters.step(s.connected() && s.daemon.port > 0, visible, [folder = dir, port = s.daemon.port](const std::string &id) {
		bool saved = false;
		cover_image(folder, id, port, &saved);
		return saved;
	}, !checking());
}

void BrowseSection::update_platform() {
	for (auto it = hosted_posters.begin(); it != hosted_posters.end();) {
		if (it->second & connected) {
			posters.include(it->first);
			it = hosted_posters.erase(it);
		} else ++it;
	}
	platform_info = browse::platform_info(rows, platform, connected);
	const auto &genres = platform_info.genres;
	if (!std::binary_search(genres.begin(), genres.end(), genre)) genre.clear();
	release = 0;
}

void BrowseSection::rebuild(bool keep) {
	const auto id = keep && cell < count() ? selected().id : "";
	games = browse::filter(rows, platform, required, query, genre, static_cast<browse::Sort>(sort == 3 ? 0 : sort), connected);
	if (sort == 3)
		std::erase_if(games, [&](const browse::Game &g) { return !ctx.prefs.watching(watch_key(rows[g.releases.front()])); });
	cell = 0;
	if (!id.empty())
		for (int i = 0; i < count(); ++i)
			if (rows[games[i].releases.front()].id == id) { cell = i; break; }
	if (!count()) in_grid = false;
	dirty = false;
}

void BrowseSection::close_details() {
	layer = Layer::Grid;
	panel.close();
	viewer.close();
	opening.clear();
	ready.clear();
	web_focus.clear();
}

void BrowseSection::choose_source() {
	part = 0;
	source = 0;
	const auto &r = selected(release);
	choices.clear();
	for (auto p : accounts)
		if (!r.gfs() || (browse::eligible(r, connected, required) & browse::service_bit(p))) choices.push_back(p);
	if (r.gfs()) {
		// Prefer a direct route over a cloud transfer. Keep MediaFire
		// available for Premiumize without assuming an account is available.
		for (auto p : {Provider::RealDebrid, Provider::AllDebrid, Provider::Premiumize}) {
			auto found = std::find(choices.begin(), choices.end(), p);
			if (found != choices.end() && !r.queued(p) && !(p == Provider::Premiumize && r.host == "mediafire.com")) {
				source = static_cast<int>(found - choices.begin());
				break;
			}
		}
		return;
	}
	const int want = r.cached & (required && required < browse::gfs_only ? required : available);
	for (size_t i = 0; i < choices.size(); ++i)
		if (want & browse::bit(choices[i])) { source = static_cast<int>(i); break; }
}

// The same open/add contract as Search. Only an explicit press adds a release. The library owns
// folder enumeration, per-file actions, Download all, streaming checks and confirmation.
void BrowseSection::launch(const SectionFrame &f) {
	if (choices.empty()) {
		ctx.navigation.open_accounts(SectionId::TorBox);
		return;
	}
	const auto &r = selected(release);
	if (pending.contains(r.key(part))) return;
	const auto provider = choices[source];
	if (r.gfs()) {
		hoster_action(provider);
		f.feedback.play(Cue::select);
		return;
	}
	pending.insert(r.hash);
	const bool hit = cached();
	const bool open = hit || LibraryHub::check_after_add(provider);
	opening = open ? r.hash : "";
	shared->hub.add_result(provider, api::search_add(lib::provider_id(provider), r.hash, r.magnet, r.name, hit, hit ? "open" : "add"),
	                       [this, provider, hash = r.hash, open](const Reply &reply) {
		pending.erase(hash);
		const bool wanted = open && opening == hash;
		if (wanted) opening.clear();
		if (!reply.ok) {
			ctx.toasts.push(reply.error.empty() ? "Could not add this release." : reply.error, ToastKind::Error, 5);
			return;
		}
		const std::string added = std::string("Added to ") + lib::provider_title(provider);
		if (!reply.json.str("select_error").empty()) {
			ctx.toasts.push(added + ". Choose the files on real-debrid.com.", ToastKind::Error, 6);
			return;
		}
		if (wanted) ready = shared->hub.open_added(provider, reply.json);
		if (!wanted || ready.empty()) ctx.toasts.push(added + ". Check your library for progress.", ToastKind::Success, 4);
	});
	f.feedback.play(Cue::select);
}

const char *BrowseSection::action_label() const {
	if (choices.empty()) return "Open Accounts";
	const auto &r = selected(release);
	if (!r.gfs()) return cached() ? "Add and view files" : "Add to library";
	if (choices[source] == Provider::TorBox && web_jobs.contains(current_url()))
		return web_jobs.at(current_url()).opened ? "View files" : "Check Web Download";
	if (r.links.size() > 1) return r.queued(choices[source]) ? "Add part to library" : "View part files";
	return r.queued(choices[source]) ? "Add to library" : "View files";
}

// A TorBox web hit is specific to the link. Ask only after the selection
// settles, with one request in flight. Never add anything to check availability.
void BrowseSection::check_web_link() {
	if (layer != Layer::Details || choices.empty() || choices[source] != Provider::TorBox ||
	    !selected(release).gfs() || !opening.empty() || panel.visible()) return;
	const auto &r = selected(release);
	if (auto job = web_jobs.find(current_url()); job != web_jobs.end()) {
		if (job->second.due(steady_ms()))
			poll_web(r);
		return;
	}
	if (web_focus != r.key(part)) {
		web_focus = r.key(part);
		web_due = steady_ms() + 500;
	}
	if (web_busy || web_cache.contains(web_focus) || steady_ms() < web_due) return;
	web_busy = true;
	auto request = api::browse_hoster("torbox", current_url(), true);
	ctx.results.submit(std::move(request), [this, key = web_focus, generation = web_epoch](const ActionResult &result) {
		web_busy = false;
		if (generation != web_epoch) return;
		const auto &value = result.reply.json["cached"];
		web_cache[key] = result.reply.ok && value.is_bool() ? int(value.as_bool()) : -1;
	});
}

// A create can return well before the item is usable. Check immediately,
// then after 3 and 8 seconds while the user is still on this link. Cross
// rechecks the ID, never submits a second create to see if the first finished.
void BrowseSection::poll_web(const browse::Release &r) {
	auto &job = web_jobs.at(current_url());
	if (job.checking) return;
	job.begin();
	ctx.results.submit(api::web_status(job.id), [this, key = r.key(part), link = current_url(), id = job.id, title = r.title](const ActionResult &result) {
		auto it = web_jobs.find(link);
		if (it == web_jobs.end() || it->second.id != id) return;
		auto &current = it->second;
		current.finish(steady_ms(), result.reply.json.flag("processing"));
		if (!active || layer != Layer::Details || choices.empty() || choices[source] != Provider::TorBox ||
		    selected(release).key(part) != key || panel.visible() || !opening.empty()) return;
		if (result.reply.ok) ready = shared->hub.open_hoster(Provider::TorBox, key, title, link, result.reply.json);
		current.opened = !ready.empty();
		if (current.opened) shared->hub.added(Provider::TorBox);
		else if (current.polls >= 3)
			ctx.toasts.push("Still waiting for TorBox. Check again here or open your library later.", ToastKind::Info, 5);
	});
}

void BrowseSection::hoster_action(Provider provider) {
	const auto &r = selected(release);
	if (!(browse::eligible(r, connected, required) & browse::service_bit(provider))) return;
	if (provider == Provider::TorBox && web_jobs.contains(current_url())) return poll_web(r);
	const auto key = r.key(part);
	if (!pending.insert(key).second) return;
	const bool transfer = r.queued(provider);
	opening = key;
	ctx.results.submit(api::browse_hoster(lib::provider_id(provider), current_url()),
	                   [this, key, provider, transfer, link = current_url(), title = r.title, generation = account_epoch](const ActionResult &result) {
		pending.erase(key);
		if (generation != account_epoch) return;
		const bool wanted = opening == key;
		if (wanted) opening.clear();
		if (!result.reply.ok) {
			ctx.toasts.push(result.reply.error.empty() ? "Could not open this host link. Try another service." : result.reply.error, ToastKind::Error, 5);
			return;
		}
		if (transfer) shared->hub.added(provider);
		if (provider == Provider::TorBox && !result.reply.json.str("web_id").empty() && shared->hub.signed_in(provider)) {
			web_jobs[link] = browse::WebDownload{result.reply.json.str("web_id")};
			if (wanted) return; // the next frame polls without another create
		}
		if (wanted && !transfer) ready = shared->hub.open_hoster(provider, key, title, link, result.reply.json);
		if (transfer && (!wanted || ready.empty()))
			ctx.toasts.push(provider == Provider::TorBox ? "Added to TorBox Web Downloads." : "Added to Premiumize Transfers.",
			                ToastKind::Success, 4);
		else if (wanted && ready.empty())
			ctx.toasts.push("No usable files returned. Try another service or link.", ToastKind::Error, 5);
	});
}

void BrowseSection::release_filters() {
	masks = {0, browse::torrents_only};
	options = {"All releases", "Torrents"};
	if (available) {
		masks.push_back(available);
		options.push_back("Cached only");
		if (available == (browse::torbox | browse::premiumize)) {
			masks.insert(masks.end(), {browse::torbox, browse::premiumize});
			options.insert(options.end(), {"TorBox cached", "Premiumize cached"});
		}
	}
	if (connected) {
		masks.push_back(browse::gfs_only);
		options.push_back("GFS links");
		if (accounts.size() > 1) {
			for (auto p : accounts) {
				masks.push_back(browse::gfs_only | browse::service_bit(p));
				options.push_back(std::string("GFS · ") + lib::provider_title(p));
			}
		}
	}
}

void BrowseSection::open_keyboard(hui::ui::Feedback &fb) {
	edit = query;
	keys.enter();
	keys.set_focus(2, 0, true);
	layer = Layer::Keyboard;
	fb.play(Cue::modal_open);
}

void BrowseSection::input_grid(const SectionFrame &f) {
	if (f.pad.is_pressed(Action::north)) return open_keyboard(f.feedback);
	if (f.pad.is_pressed(Action::west)) {
		run_rail_action(RailAction::Refresh, f.feedback);
		return;
	}
	const auto nav = f.pad.nav;
	const int dx = nav == Direction::left ? -1 : nav == Direction::right ? 1 : 0;
	const bool cross = f.pad.is_pressed(Action::confirm);
	if (in_grid) {
		if (dx < 0 && cell % cols == 0) rail = true;
		else if (dx && (dx < 0 || (cell % cols < cols - 1 && cell + 1 < count()))) cell += dx;
		else if (nav == Direction::up && cell < cols) in_grid = false;
		else if (nav == Direction::up || nav == Direction::down) cell = move_rows(cell, count(), grid, 1, nav == Direction::up ? -1 : 1);
		else if (int step = pages.step(f.pad, f.dt)) cell = move_rows(cell, count(), grid, 2, step);
		if (cross) {
			layer = Layer::Details;
			release = 0;
			for (size_t i = 0; i < games[cell].releases.size(); ++i)
				if (rows[games[cell].releases[i]].cached) { release = static_cast<int>(i); break; }
			choose_source();
			detail_row = games[cell].releases.size() > 1 ? Version : selected(release).links.size() > 1 ? Part :
			             choices.size() > 1 ? Service : Submit;
			f.feedback.play(Cue::modal_open);
		}
	} else if (control < 0) {
		if (dx < 0 && tabs().index == 0) rail = true;
		else if (dx) goto_tab(tabs().index + dx, f.feedback);
		else if (nav == Direction::down || cross) {
			control = 0;
			in_grid = cross && count() > 0;
			f.feedback.play(Cue::focus);
		}
		return;
	} else {
		if (nav == Direction::up) {
			control = -1;
			f.feedback.play(Cue::focus);
			return;
		}
		if (dx < 0 && !control) rail = true;
		else if (dx) control = std::clamp(control + dx, 0, 4);
		else if (nav == Direction::down && count()) in_grid = true;
		if (cross) {
			if (!control) return open_keyboard(f.feedback);
			if (control == 4) {
				run_rail_action(RailAction::Refresh, f.feedback);
				return;
			}
			if (control == 1) {
				release_filters();
				menu = static_cast<int>(std::find(masks.begin(), masks.end(), required) - masks.begin());
			} else if (control == 2) {
				const auto &genres = platform_info.genres;
				options = {"All genres"};
				options.insert(options.end(), genres.begin(), genres.end());
				menu = genre.empty() ? 0 : static_cast<int>(std::find(options.begin(), options.end(), genre) - options.begin());
			} else {
				options.assign(std::begin(sorts), std::end(sorts));
				menu = sort;
			}
			layer = Layer::Menu;
			f.feedback.play(Cue::modal_open);
		}
	}
	if (nav != Direction::none) f.feedback.play(Cue::focus);
}

void BrowseSection::input_menu(const SectionFrame &f) {
	const int dy = f.pad.nav == Direction::up ? -1 : f.pad.nav == Direction::down ? 1 : 0;
	if (dy) {
		menu = std::clamp(menu + dy, 0, static_cast<int>(options.size()) - 1);
		f.feedback.play(Cue::focus);
	}
	if (f.pad.is_pressed(Action::confirm)) {
		if (control == 1) required = masks[menu];
		else if (control == 2) genre = menu ? options[menu] : "";
		else sort = menu;
		layer = Layer::Grid;
		rebuild(false);
		f.feedback.play(Cue::select);
	}
}

void BrowseSection::input_details(const SectionFrame &f) {
	if (!opening.empty() || !ready.empty()) return;
	if (f.pad.is_pressed(Action::west)) {
		auto key = watch_key(selected());
		if (!ctx.prefs.toggle_watch(key)) {
			ctx.toasts.push(tr("Cannot add more titles"), ToastKind::Error);
			return;
		}
		bool saved = ctx.prefs.watching(key);
		ctx.toasts.push(tr(saved ? "Added to watch list" : "Removed from watch list"), ToastKind::Info);
		f.feedback.play(Cue::select);
		if (sort == 3 && !saved) { close_details(); rebuild(true); }
		return;
	}
	if (f.pad.is_pressed(Action::north)) {
		const auto &r = selected(release);
		std::vector<std::string> lines{r.name, format_bytes(r.bytes)};
		if (!r.author.empty()) lines.push_back("Uploaded by " + r.author);
		if (!r.updated.empty()) lines.push_back("Updated " + r.updated);
		if (!r.seeders.empty()) lines.push_back("Seeders at export  " + r.seeders);
		if (r.gfs()) {
			lines.push_back(join({"GFS", r.format, r.title_id, r.version, r.host}));
			lines.push_back("Supported by " + browse::services(r.supported));
			if (r.links.size() > 1)
				for (size_t i = 0; i < r.links.size(); ++i)
					lines.push_back("Part " + std::to_string(i + 1) + "  " + browse::host_of(r.links[i]));
		} else lines.push_back("Info hash  " + r.hash);
		lines.push_back("");
		lines.push_back("== Game ==");
		lines.push_back(join({browse::label(platform), r.title, r.date, r.genres}));
		if (!r.studio.empty()) lines.push_back("Developer  " + r.studio);
		if (!r.publisher.empty()) lines.push_back("Publisher  " + r.publisher);
		if (!r.modes.empty()) lines.push_back(r.modes);
		lines.push_back("");
		lines.push_back(r.description);
		viewer.open("Release details", lines);
		f.feedback.play(Cue::modal_open);
		return;
	}
	const int versions = static_cast<int>(games[cell].releases.size());
	const int providers = static_cast<int>(choices.size());
	const auto nav = f.pad.nav;
	const int dx = nav == Direction::left ? -1 : nav == Direction::right ? 1 : 0;
	const bool cross = f.pad.is_pressed(Action::confirm);
	const auto parts = selected(release).links.size();
	const bool enabled[] = {versions > 1, parts > 1, providers > 1, true};
	if (nav == Direction::up || nav == Direction::down || (cross && detail_row != Submit)) {
		const int step = nav == Direction::up ? -1 : 1;
		for (int next = detail_row + step; next >= Version && next <= Submit; next += step) {
			if (!enabled[next]) continue;
			detail_row = next;
			break;
		}
	} else if (detail_row == Version && dx) {
		release = (release + dx + versions) % versions;
		choose_source();
	} else if (detail_row == Part && dx && parts > 1) {
		part = (part + parts + dx) % parts;
	} else if (detail_row == Service && dx && providers > 1) {
		source = (source + dx + providers) % providers;
	} else if (cross) return launch(f);
	if (nav != Direction::none || cross) f.feedback.play(Cue::focus);
}

Rect BrowseSection::button(int i) const {
	constexpr float x[] = {466, 854, 1128, 1422, 1632, 1826};
	if (i < 0) return platform_tab(tabs().index);
	const int end = i + 1;
	return {x[i], 200, x[end] - x[i] - 12, 54};
}

void BrowseSection::update(const SectionFrame &f) {
	rail = false;
	viewer.update(f);
	const bool panel_input = viewer.visible() || panel.input(f);
	if (!panel_input && !panel.visible() && f.focused) {
		switch (layer) {
		case Layer::Grid: input_grid(f); break;
		case Layer::Menu: input_menu(f); break;
		case Layer::Details: input_details(f); break;
		case Layer::Keyboard:
			if (keys.handle(f.pad, f.feedback) == hui::ui::Event::activated) {
				query = edit;
				layer = Layer::Grid;
				rebuild(false);
				in_grid = count() > 0;
			}
			break;
		}
	}
	if (!ready.empty()) {
		const auto *e = shared->hub.find(ready);
		if (e && f.focused && layer == Layer::Details && !panel.visible()) {
			panel.open(*e);
			f.feedback.play(Cue::modal_open);
		} else ctx.toasts.push("Added to your library.", ToastKind::Success);
		ready.clear();
	}
	if (f.focused && f.snapshot.connected()) check_web_link();
	panel.animate(f);
	if (layer == Layer::Keyboard) {
		keys.style.reduced_motion = ctx.reduced_motion;
		keys.set_length(character_count(edit));
		keys.set_active(true);
		keys.update(f.dt);
	}
	const bool on = f.focused && !dialog_open() && !rail;
	cards.focus(on && in_grid ? cell - first() : -1);
	controls.focus(on && !in_grid ? control : -1);
	tabs_depth.focus(on && !in_grid && control < 0 ? tabs().index : -1);
	tabs_depth.update(f.dt, ctx.reduced_motion);
	cards.update(f.dt, ctx.reduced_motion);
	controls.update(f.dt, ctx.reduced_motion);
	focus = on ? (in_grid ? card(cell - first()) : button(control)) : Rect{};
	for (int i = first(); i < std::min(first() + page_size, count()); ++i) {
		const bool large = layer == Layer::Details && i == cell;
		const auto &r = large ? selected(release) : rows[games[i].releases.front()];
		// The background writer owns a missing ID until its atomic write completes.
		if (r.cover.empty() || posters.pending(r.cover)) {
			covers[i - first()] = {};
			continue;
		}
		auto cover = ctx.images.poster(r.cover, [folder = dir, id = r.cover, port = f.snapshot.daemon.port] {
			return downscale_box(cover_image(folder, id, port), 300, 410);
		});
		// The larger texture is only needed for the open poster. Keep using the thumbnail until it arrives.
		if (large && cover.texture) {
			auto hd = ctx.images.poster("large-" + r.cover, [folder = dir, id = r.cover, port = f.snapshot.daemon.port] {
				return cover_image(folder, id, port);
			}, true);
			if (hd.texture) cover = hd;
		}
		covers[i - first()] = cover;
	}
	build_hints();
}

void BrowseSection::build_hints() {
	tips.clear();
	if (layer == Layer::Keyboard) {
		tips = {{Button::cross, "Type"}, {Button::square, "Delete"}, {Button::triangle, "Space"}, {Button::l2, "Shift / Symbols", Button::r2}};
	} else if (layer == Layer::Menu) {
		tips = {{Button::dpad, "Choose"}, {Button::cross, "Apply"}};
	} else if (layer == Layer::Details) {
		if (!opening.empty()) return;
		if (detail_row != Submit) tips = {{Button::dpad, detail_row == Part ? "Choose part" :
		                                   detail_row == Service ? "Choose service" : "Choose release"}, {Button::cross, "Next"}};
		else if (!pending.contains(selected(release).key(part)) && (choices.empty() || choices[source] != Provider::TorBox ||
		         !web_jobs.contains(current_url()) || !web_jobs.at(current_url()).checking))
			tips.push_back({Button::cross, action_label()});
		tips.push_back({Button::square, tr(ctx.prefs.watching(watch_key(selected())) ? "Unwatch" : "Watch")});
		tips.push_back({Button::triangle, "More info"});
	} else {
		if (in_grid) tips.push_back({Button::cross, "Details"});
		else if (control < 0) tips.push_back({Button::cross, count() ? "View games" : "Filters"});
		else if (control != 4 || !loading.valid()) tips.push_back({Button::cross, control == 0 ? "Search" : control == 4 ? "Refresh" : "Choose"});
		if (in_grid && count() > page_size) tips.push_back({Button::l2, "Page", Button::r2});
		if (control || in_grid) tips.push_back({Button::triangle, "Search"});
		if (!loading.valid() && (control != 4 || in_grid)) tips.push_back({Button::square, "Refresh"});
	}
}

void BrowseSection::poster(DrawList &list, Rect r, const browse::Release &row, Picture p, float dim) const {
	const auto &k = tokens();
	list.shadow(r, 16, 16, Color{0, 0, 0, 0.38f});
	if (p.texture) {
		list.image(p.texture, r, hui::gfx::kFullUv, dimmed({1, 1, 1, 1}, dim), 16);
		return;
	}
	const Color palette[] = {{0.26f, 0.28f, 0.43f, 1}, {0.15f, 0.37f, 0.39f, 1}, {0.46f, 0.28f, 0.23f, 1}, {0.35f, 0.24f, 0.38f, 1}};
	list.gradient_rect(r, 16, palette[static_cast<unsigned char>(row.id.empty() ? 0 : row.id.front()) % 4], k.card);
	draw_section_icon(list, ctx.fonts, SectionId::Browse, r.cx(), r.y + r.h * 0.31f, 44, k.text.with_alpha(0.45f));
	hui::ui::paragraph(list, ctx.fonts.semibold, row.title, r.cx(), r.cy(), 25, r.w - 24, 30, k.text, 3, Align::center);
}

void BrowseSection::draw_grid(const SectionDraw &d) const {
	const auto &k = tokens();
	const auto &fonts = ctx.fonts;
	auto &list = d.list;
	// Match the width to the platform buttons, leaving room for the page and cache status.
	list.bordered_rect({466, 143, platform_count * 102.0f + 4, 50}, 17, k.card, 1, k.line);
	for (int i = 0; i < platform_count; ++i) {
		const Rect r = platform_tab(i);
		const bool selected_tab = i == tabs().index;
		const bool on = tabs_depth.focused() == i;
		DepthScope lift(list, r, tabs_depth, i);
		if (selected_tab)
			list.bordered_rect(r, 13, on ? k.accent : k.accent.with_alpha(0.16f), 2, k.accent);
		text(list, fonts.semibold, browse::platforms[i], r.cx(), baseline(r.cy(), 25), 25,
		     lift.tint(on ? k.accent_text : selected_tab ? k.accent : k.muted), Align::center);
	}
	std::string release_label = "All releases";
	if (required == browse::torrents_only) release_label = "Torrents";
	else if (required & browse::gfs_only) release_label = required == browse::gfs_only ? "GFS links" : "GFS · " + browse::services(required, true);
	else if (required) release_label = required == available ? "Cached only" : required == browse::torbox ? "TorBox cached" : "PM cached";
	const std::string labels[] = {query.empty() ? "Search games" : query, release_label,
	    genre.empty() ? "All genres" : genre, tr(sorts[sort]), loading.valid() ? "Loading…" : "Refresh"};
	for (int i = 0; i < 5; ++i) {
		const Rect r = button(i);
		const bool on = controls.focused() == i;
		DepthScope lift(list, r, controls, i);
		list.bordered_rect(r, 18, lift.tint(on ? k.accent : k.card), 2, on ? k.accent : k.line);
		const Color ink = on ? k.accent_text : (i == 1 && required) || (i == 2 && !genre.empty()) ? k.accent : k.text;
		if (i == 0) draw_section_icon(list, fonts, SectionId::Search, r.x + 34, r.cy(), 32, ink);
		const bool drop = i > 0 && i < 4;
		const float inset = i == 0 ? 62 : 22;
		text(list, fonts.semibold, fitted(fonts.semibold, labels[i], 25, r.w - inset - (drop ? 52 : 18)),
		     r.x + inset, baseline(r.cy(), 25), 25, ink);
		if (drop) {
			const float x = r.x + r.w - 30;
			list.line(x - 7, r.cy() - 3, x, r.cy() + 4, 3, ink);
			list.line(x, r.cy() + 4, x + 7, r.cy() - 3, 3, ink);
		}
	}
	std::string status;
	if (checking()) {
		status = join({tb.progress(torrents), pm.progress(torrents)});
	} else if (tb.failed() || pm.failed()) {
		status = join({tb.failed() ? tb.progress(torrents) : "", pm.failed() ? pm.progress(torrents) : "", "OPTIONS to retry"});
	} else if (!error.empty()) status = error;
	else if (connected) status = browse::services(connected, true);
	else status = "Connect a service for GFS links";
	if (posters.remaining())
		status = join({status, "Posters  " + std::to_string(posters.total() - posters.remaining()) + " / " + std::to_string(posters.total())});
	else if (posters.failed() && error.empty() && !tb.failed() && !pm.failed())
		status = join({status, "Posters unavailable  " + std::to_string(posters.failed())});
	const std::string total = std::to_string(count()) + (count() == 1 ? " game" : " games");
	const auto page = "Page " + std::to_string(1 + cell / page_size) + " of " + std::to_string((count() + page_size - 1) / page_size);
	const auto summary = join({total, count() > page_size ? page : ""});
	constexpr float summary_x = 490 + platform_count * 102;
	text(list, fonts.semibold, summary, summary_x, 177, 24, k.text);
	const float remaining = std::max(0.0f, 1812 - summary_x - fonts.semibold.measure(summary, 24) - 24);
	text(list, fonts.regular, fitted(fonts.regular, status, 24, remaining), 1812, 177, 24,
	     tb.failed() || pm.failed() || !error.empty() ? k.warn : k.muted, Align::right);
	if (!count()) {
		const bool absent = !rows.empty() && !platform_info.releases;
		const bool wait = loading.valid() || (!absent && required && required < browse::gfs_only && checking());
		std::string heading = wait ? loading.valid() ? "Loading the catalog…" : "Checking your services…" :
		                      rows.empty() ? "Catalog unavailable" : absent ? std::string("No ") + browse::label(platform) + " releases saved" : "No matching games";
		std::string note = wait ? "" : rows.empty() ? error : sort == 3 ? tr("Open Details and press Square to watch a game.") : absent ? "Press Square to refresh the catalog or switch platforms." : "Try another search or change the filters.";
		text(list, fonts.display, heading, d.area.cx(), 540, 42, k.text, Align::center);
		text(list, fonts.regular, note, d.area.cx(), 602, 27, k.muted, Align::center);
		return;
	}
	for (int i = 0; i < page_size && i + first() < count(); ++i) {
		const auto &game = games[i + first()];
		const auto &r = rows[game.releases.front()];
		const Rect box = card(i), cover{box.x, box.y, box.w, 271};
		DepthScope lift(list, box, cards, i);
		const bool on = cards.focused() == i;
		if (on) list.shadow(cover, 16, 22, k.accent.with_alpha(0.6f));
		poster(list, cover, r, covers[i], lift.dim());
		if (on) list.bordered_rect({cover.x - 4, cover.y - 4, cover.w + 8, cover.h + 8}, 19, Color{0, 0, 0, 0}, 4, k.accent);
		if (game.cached) {
			const std::string badge = game.cached == 3 ? "TB + PM" : game.cached == 1 ? "TB" : "PM";
			const Rect tag{box.x + 10, box.y + 10, fonts.semibold.measure(badge, 24) + 35, 38};
			list.rounded_rect(tag, 12, k.page.with_alpha(0.94f));
			list.circle(tag.x + 14, tag.cy(), 5, k.success);
			text(list, fonts.semibold, badge, tag.x + 26, baseline(tag.cy(), 24), 24, k.success);
		}
		if (game.supported) {
			const auto badge = "GFS  " + browse::services(game.supported, true);
			const Rect tag{box.x + 10, box.y + cover.h - 46, fonts.semibold.measure(badge, 20) + 22, 36};
			list.rounded_rect(tag, 11, k.page.with_alpha(0.94f));
			text(list, fonts.semibold, badge, tag.x + 11, baseline(tag.cy(), 20), 20, k.accent);
		}
		text(list, fonts.semibold, fitted(fonts.semibold, r.title, 24, box.w), box.x, box.y + 304, 24, lift.tint(on ? k.accent : k.text));
	}
	if (count() > page_size) {
		list.rounded_rect({466, 925, 1348, 5}, 2, k.line);
		const float step = 1348.0f / ((count() + page_size - 1) / page_size);
		list.rounded_rect({466 + step * (cell / page_size), 925, step, 5}, 2, k.accent);
	}
}

void BrowseSection::draw_menu(const SectionDraw &d) const {
	auto &list = d.overlay;
	const auto &k = tokens();
	const int n = static_cast<int>(options.size()), shown = std::min(9, n);
	const int start = std::clamp(menu - 4, 0, n - shown);
	const Rect box{button(control).x - 90, 264, 468, 32.0f + 70 * shown};
	veil(list, 0.65f);
	Painter paint(list, ctx.fonts, ctx.glass_theme, d.glass_texture);
	glass_panel(list, paint, ctx.glass_theme, box);
	for (int i = 0; i < shown; ++i) {
		Rect r{box.x + 14, box.y + 16 + 70 * i, box.w - 28, 66};
		const bool on = i + start == menu;
		if (on) list.rounded_rect(r, 14, k.accent);
		paint.body(fitted(ctx.fonts.regular, tr(options[start + i]), 26, r.w - 45), r.x + 20, baseline(r.cy(), 26), 26, on ? k.accent_text : k.text);
	}
	if (n > shown) list.rounded_rect({box.x + box.w - 9, box.y + 16 + start * 630.0f / n, 4, shown * 630.0f / n}, 2, k.accent);
}

void BrowseSection::draw_details(const SectionDraw &d) const {
	auto &list = d.list;
	const auto &fonts = ctx.fonts;
	const auto &k = tokens();
	const auto &r = selected(release);
	const int n = static_cast<int>(games[cell].releases.size());
	const bool has = !choices.empty();
	const int bit = has ? browse::bit(choices[source]) : 0;
	const std::string provider = has ? lib::provider_title(choices[source]) : "";
	const bool waiting = bit && !(r.checked & bit) && (bit == 1 ? tb : pm).busy(torrents);
	const auto job = web_jobs.find(current_url());
	const bool added = has && choices[source] == Provider::TorBox && job != web_jobs.end();
	const bool busy = pending.contains(r.key(part)) || (added && job->second.checking);
	const bool queued = has && r.gfs() && r.queued(choices[source]);
	const auto web = web_cache.find(r.key(part));
	const bool web_hit = queued && choices[source] == Provider::TorBox && web != web_cache.end() && web->second == 1;
	const bool uncertain = has && choices[source] == Provider::Premiumize && r.host == "mediafire.com";
	const auto status = !has ? "Sign in to a service" : added ? (job->second.opened ? "Ready" : job->second.processing ? "Processing" : "In Web Downloads") : r.gfs() ? (web_hit ? "Web download cached" : queued ? "Cloud transfer" : uncertain ? "Check link" : "Direct unlock") :
	                    LibraryHub::check_after_add(choices[source]) ? "Check after adding" : cached() ? "Cached" : waiting ? "Checking…" :
	                    bit && !(r.checked & bit) ? "Cache unknown" : "Library only";
	const auto score = r.rating ? "IGDB  " + std::to_string(r.rating) + " / 100" : "";
	const auto fact = join({browse::label(platform), r.year, score});
	Painter paint(list, fonts, ctx.theme);
	const Rect info{456, 142, 564, 790};
	list.gradient_rect(info, 24, k.raised, k.card.with_alpha(0.94f));
	list.circle(info.cx(), 387, 223, k.accent.with_alpha(0.06f));
	poster(list, {555, 167, 366, 486}, r, covers[cell - first()]);
	text(list, fonts.semibold, fact, info.cx(), 702, 25, k.accent, Align::center);
	hui::ui::paragraph(list, fonts.display, r.title, info.cx(), 752, 36, 510, 41, k.text, 2, Align::center);
	text(list, fonts.regular, fitted(fonts.regular, r.studio, 24, 510), info.cx(), 837, 24, k.muted, Align::center);
	text(list, fonts.semibold, fitted(fonts.semibold, join({provider, format_bytes(r.bytes), r.gfs() ? "GFS" : cached() ? "Cached" : ""}), 25, 506),
	     info.cx(), 889, 25, cached() ? k.success : k.text, Align::center);
	if (panel.visible()) return;

	paint.panel({1044, 142, 780, 790});
	constexpr float x = 1076, w = 716;
	const auto heading = r.gfs() ? join({"GFS", r.format, r.title_id, r.version}) : r.genres.empty() ? "About this game" : r.genres;
	text(list, fonts.semibold, fitted(fonts.semibold, heading, 26, w), x, 193, 26, k.accent);
	const std::string fallback = r.gfs() ? "Each link can be a mirror, a separate part or an add-on. Check the link name before choosing." : "No description available.";
	hui::ui::paragraph(list, fonts.regular, r.description.empty() ? fallback : r.description,
	                   x, 236, 25, w, 32, k.text, 4);
	const auto selector = [&](Rect box, bool on, bool adjustable) {
		list.bordered_rect(box, 16, on ? k.accent.with_alpha(0.10f) : k.raised, on ? 3 : 1, on ? k.accent : k.line);
		if (!adjustable) return;
		for (int side : {-1, 1}) {
			const auto cx = box.cx() + side * (box.w / 2 - 22);
			for (int y : {-1, 1}) list.line(cx - side * 4, box.cy() + y * 8, cx + side * 4, box.cy(), 3, on ? k.accent : k.muted);
		}
	};
	const bool multipart = r.links.size() > 1;
	selector({x, 361, w, multipart ? 82.0f : 154.0f}, detail_row == Version, n > 1);
	const auto versions = "Release " + std::to_string(release + 1) + " of " + std::to_string(n);
	const std::string services = r.cached == 3 ? "TorBox + Premiumize" : r.cached == 1 ? "TorBox" : r.cached == 2 ? "Premiumize" : "";
	if (!services.empty()) text(list, fonts.semibold, services, x + w - 44, 399, 24, k.success, Align::right);
	text(list, fonts.semibold, join({versions, format_bytes(r.bytes)}), x + 44, multipart ? 394 : 399, 24, k.accent);
	if (multipart) {
		text(list, fonts.regular, fitted(fonts.regular, join({r.name, "Supports " + browse::services(r.supported, true)}),
		     23, w - 88), x + 44, 425, 23, k.text);
		selector({x, 454, w, 61}, detail_row == Part, true);
		const auto position = "Part " + std::to_string(part + 1) + " of " + std::to_string(r.links.size());
		text(list, fonts.semibold, fitted(fonts.semibold, join({position, browse::host_of(current_url())}),
		     24, w - 88), x + 44, 493, 24, k.text);
	} else if (r.gfs()) {
		text(list, fonts.semibold, fitted(fonts.semibold, join({r.host, r.link_name}), 24, w - 88), x + 44, 442, 24, k.text);
		text(list, fonts.regular, fitted(fonts.regular, "Supports " + browse::services(r.supported), 22, w - 88), x + 44, 483, 22, k.muted);
	} else hui::ui::paragraph(list, fonts.regular, r.name, x + 44, 434, 24, w - 88, 30, k.text, 3);

	selector({x, 530, w, 72}, detail_row == Service, choices.size() > 1);
	if (has) draw_section_icon(list, fonts, lib::section_of(choices[source]), x + 63, 566, 36, k.text);
	text(list, fonts.semibold, provider, x + 96, 575, 26, k.text);
	text(list, fonts.semibold, status, x + w - 44, 575, 25, cached() ? k.success : k.muted, Align::right);
	const auto &files = r.files[bit == browse::torbox ? 0 : 1];
	if (r.gfs() && has) {
		const auto message = added ? (job->second.opened ? "Choose files to install or download from TorBox." :
		                     "TorBox is preparing the files. You can leave this screen and check your library later.") :
		                     web_hit ? "TorBox has this link cached. Add it to Web Downloads to open the files when ready." :
		                     queued ? "The service fetches this link first. Open your library when it finishes to install or download files." :
		                     uncertain ? "MediaFire may be temporarily unavailable on Premiumize. Check this link or choose another service." :
		                     "View files to check this link. You can stream-install a .pkg or download the file after the service resolves it.";
		hui::ui::paragraph(list, fonts.regular, message, x, 648, 25, w, 33, k.text, 3);
	} else if (cached() && !files.empty()) {
		text(list, fonts.semibold, "File preview", x, 643, 24, k.muted);
		for (size_t i = 0; i < std::min<size_t>(3, files.size()); ++i) {
			const float y = 677 + 32 * i;
			list.circle(x + 7, y - 8, 4, k.success);
			text(list, fonts.regular, fitted(fonts.regular, files[i], 24, w - 26), x + 24, y, 24, k.text);
		}
	} else {
		const std::string note = !has ? "Connect an account to add this release to your library." :
		    LibraryHub::check_after_add(choices[source]) ? "Add to your library. If the files are ready after three seconds, they open here." :
		    cached() ? "Open this release to choose individual files or download the whole folder." :
		    waiting ? "Checking this release. You can also add it to your library now." :
		    "Add this release to your library and wait for the transfer to finish before downloading.";
		hui::ui::paragraph(list, fonts.regular, note, x, 658, 26, w, 35, k.muted, 3);
	}
	std::string action = action_label();
	if (busy) {
		if (added) action = "Checking Web Download…";
		else if (r.gfs()) action = queued ? "Adding to library…" : "Resolving link…";
		else action = has && LibraryHub::check_after_add(choices[source]) ? "Adding and checking files…" : "Adding…";
	}
	paint.button({x, 772, w, 72}, action, hui::ui::ButtonKind::primary, {detail_row == Submit ? 1.0f : 0.0f, 0, busy});
	const auto note = !has ? "Settings   /   Accounts" : multipart ? "Choose each part in order. Mirrors are separate releases." :
	                  added && !job->second.opened ?
	                  "Check again to see if TorBox can deliver the file." : r.gfs() ? "Host support does not guarantee this link is online." :
	                  cached() ? "Choose files to install or download from " + provider + "." : "The transfer runs on " + provider + ".";
	text(list, fonts.regular, fitted(fonts.regular, note, 24, w), x + w / 2, 889, 24, k.muted, Align::center);
}

void BrowseSection::draw(const SectionDraw &d) const {
	if (layer == Layer::Details && cell < count()) draw_details(d);
	else draw_grid(d);
	if (layer == Layer::Menu) draw_menu(d);
	if (layer == Layer::Keyboard) {
		auto &list = d.overlay;
		Painter paint(list, ctx.fonts, ctx.glass_theme, d.glass_texture);
		glass_panel(list, paint, ctx.glass_theme, keyboard);
		paint.field({484, 472, 1312, 60}, edit, true, {1, 0, false});
		hui::ui::Canvas canvas{list, ctx.fonts, d.glass_texture, d.time};
		keys.draw(canvas);
	}
	panel.draw(d);
	viewer.draw(d);
}

} // namespace

std::unique_ptr<Section> make_browse_section(SectionContext &context, std::shared_ptr<LibraryShared> library) {
	return std::make_unique<BrowseSection>(context, std::move(library));
}

} // namespace dm::ui
