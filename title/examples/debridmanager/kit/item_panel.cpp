// Debrid Manager - the panel of one library item. See item_panel.hpp for what it does and who opens it; core/library.hpp and
// core/library_hub.hpp hold the rules.
#include "item_panel.hpp"

#include "../core/shell_model.hpp"
#include "light_draw.hpp"
#include "theme.hpp"
#include "ui_util.hpp"
#include "ui/motion.hpp"

#include <algorithm>
#include <cmath>

namespace dm::ui {

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;
using hui::audio::Cue;
using hui::ui::Button;
using hui::ui::ButtonKind;
using hui::ui::Hint;
using hui::ui::Look;
using hui::ui::Painter;

namespace {

using Act = lib::ActSpec;

constexpr float kPanelW = 780.0f;
constexpr float kRowH = 72.0f, kRowGap = 8.0f;
// App::content_rect(): sections draw into SectionDraw::area, but update() is not handed it
constexpr Rect kArea{456.0f, 142.0f, 1368.0f, 790.0f};

// debrid-manager: Task 8. The confirmation offers "[] Choose folder" (the folder picker, folder_picker.hpp); the folder it chooses
// is where this one download goes, and the service's default folder is left alone (Settings > Downloads changes that).
constexpr bool kFolderPicker = true;

std::string joined(const std::vector<std::string> &parts) {
	std::string out;
	for (const std::string &p : parts) {
		if (p.empty())
			continue;
		if (!out.empty())
			out += "  \xC2\xB7  ";
		out += p;
	}
	return out;
}

// A name in at most `max_lines` lines. Names are often one long token ("The.Long.Name-GROUP"), so a line also
// breaks after . - _ / and, failing that, inside a word; the last line ends in an ellipsis when text is left over.
std::vector<std::string> wrap_name(const hui::ui::FontRef &font, const std::string &text, float size, float width, size_t max_lines) {
	std::vector<std::string> lines;
	std::string line;
	size_t last_break = std::string::npos;
	size_t i = 0;
	while (i < text.size()) {
		size_t n = 1;
		while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0) == 0x80)
			n++;
		const std::string ch = text.substr(i, n);
		i += n;
		if (ch == " " && line.empty())
			continue;
		line += ch;
		if (ch == " " || ch == "." || ch == "-" || ch == "_" || ch == "/")
			last_break = line.size();
		if (font.measure(line, size) > width) {
			std::string head, tail;
			if (last_break != std::string::npos && last_break > 0 && last_break < line.size()) {
				head = line.substr(0, last_break);
				tail = line.substr(last_break);
			} else {
				head = line.substr(0, line.size() - n);
				tail = ch;
			}
			while (!head.empty() && head.back() == ' ')
				head.pop_back();
			if (!head.empty())
				lines.push_back(head);
			line = tail;
			last_break = std::string::npos;
		}
	}
	if (!line.empty())
		lines.push_back(line);
	if (lines.size() > max_lines) {
		lines.resize(max_lines);
		lines.back() = font.font->fit(lines.back() + " \xE2\x80\xA6", size, width);
	}
	return lines;
}

const char *hint_of(Act::What what) {
	switch (what) {
	case Act::What::DownloadAll: return "Download all";
	case Act::What::Zip: return "Download as ZIP";
	case Act::What::Download: return "Download";
	case Act::What::InstallImage:
	case Act::What::Install: return "Install";
	case Act::What::InstallAll: return "Install all";
	case Act::What::Retry: return "Try again";
	}
	return "Select";
}

} // namespace

float item_chip(DrawList &list, const hui::ui::Fonts &fonts, float x, float cy, const std::string &text, Color fg) {
	const hui::ui::FontRef &font = fonts.semibold;
	const float w = font.measure(text, 24.0f) + 30.0f;
	chip_fill(list, {x, cy - 18.0f, w, 36.0f}, 18.0f, fg);
	hui::ui::text(list, font, text, x + w / 2.0f, util::baseline(cy, 24.0f), 24.0f, fg, Align::center);
	return w;
}

std::string item_meta(const LibraryHub &hub, const lib::Entry &e) {
	std::string size;
	if (e.size != lib::kUnknown) {
		size = format_bytes(e.size);
	} else if (e.group && !e.has_files && hub.files_state(e).error.empty()) {
		size = "Calculating size...";
	} else {
		size = "Size unavailable";
	}
	std::string files;
	const lib::Capabilities cap = lib::capabilities(e);
	if (cap.multiple) {
		const size_t n = e.has_files ? e.files.size() : e.source == lib::Source::RdTorrents ? e.links.size() : 0;
		if (n > 0)
			files = std::to_string(n) + (n == 1 ? " file" : " files");
	}
	return joined({size, files, lib::format_date(e.added, hub.month_first())});
}

ItemPanel::ItemPanel(SectionContext &context, LibraryHub &hub, bool alongside_metadata)
    : context_(context), hub_(hub), alongside_metadata_(alongside_metadata), picker_(context), space_(context) {
	files_skeleton_.style.theme = context_.glass_theme;
	files_skeleton_.style.kind = hui::ui::SkeletonKind::list_row;
	files_skeleton_.style.rows = 4;
	files_skeleton_.style.row_height = kRowH;
	files_skeleton_.style.row_gap = kRowGap;
}

void ItemPanel::close() {
	close_confirm();
	details_open_ = false;
	details_amount_ = confirm_amount_ = 0.0f;
	if (picker_.is_open())
		picker_.back();
	// the question is the hub's and stays there: it is shown again when a screen with this panel is back
	space_.close();
	space_picking_ = false;
}

bool ItemPanel::back() {
	if (picker_.is_open())
		return picker_.back();
	if (space_.is_open())
		return space_.back();   // Cancel: the rest is not queued
	if (confirm_open_) {
		close_confirm();
		return true;
	}
	if (details_open_) {
		details_open_ = false;
		return true;
	}
	return false;
}

ItemPanel::PanelGeometry ItemPanel::panel_geometry(const lib::Entry &e) const {
	PanelGeometry g;
	g.panel = {kArea.x + kArea.w - kPanelW, 118.0f, kPanelW, 832.0f};
	g.title = wrap_name(context_.fonts.semibold, e.name, 32.0f, kPanelW - 64.0f, 3);
	const float top = g.panel.y + 28.0f;
	g.meta_baseline = top + static_cast<float>(g.title.size()) * 40.0f + 30.0f;
	g.actions_y = g.meta_baseline + 28.0f;
	g.label_y = g.actions_y + 64.0f + 44.0f;
	const float list_top = g.label_y + 22.0f;
	g.files = {g.panel.x + 16.0f, list_top, kPanelW - 32.0f, g.panel.y + g.panel.h - 24.0f - list_top};
	return g;
}

Rect ItemPanel::action_rect(const PanelGeometry &g, size_t i, const std::vector<Act> &acts) const {
	float x = g.panel.x + 32.0f;
	for (size_t k = 0; k < i; k++)
		x += action_width(acts[k]) + 16.0f;
	return {x, g.actions_y, action_width(acts[i]), 64.0f};
}

float ItemPanel::action_width(const Act &a) const { return std::max(200.0f, context_.fonts.semibold.measure(a.label, 28.0f) + 64.0f); }

// ---- details ----
const lib::Entry *ItemPanel::details_entry() const { return details_open_ || details_amount_ > 0.02f ? hub().find(details_key_) : nullptr; }
void ItemPanel::open(const lib::Entry &e) {
	details_key_ = e.key;
	details_open_ = true;
	action_ = 0;
	file_ = -1;
	file_scroll_.position.snap(0.0f);
	hub().load_inventory(e);
	inv_ = hub().inventory(e);
	inv_age_ = 0.0f;
}

std::vector<ItemPanel::Row> ItemPanel::rows_for(const lib::Entry &e, const lib::Inventory &inv) const {
	std::vector<Row> rows;
	const bool multiple = lib::capabilities(e).multiple;
	if (!inv.known)
		return rows;
	if (!multiple || inv.paired || inv.links.empty()) {   // the one file of an item is named too
		for (const lib::FileEntry &f : inv.files)
			rows.push_back({f.label.empty() ? lib::base_of(f.path) : f.label, f.size, lib::is_disk_image(f.path), lib::is_pkg(f.path), false});
	} else {
		for (size_t i = 0; i < inv.links.size(); i++)
			rows.push_back({"Link " + std::to_string(i + 1), lib::kUnknown, false, false, true});
	}
	return rows;
}

lib::Plan ItemPanel::plan_for(const lib::Entry &e, const lib::Inventory &inv, Act::What what) const {
	const bool by_link = e.provider == lib::Provider::RealDebrid && !inv.paired;
	switch (what) {
	case Act::What::DownloadAll: return lib::plan_download_all(e, inv);
	case Act::What::Zip: return lib::plan_zip(e);
	case Act::What::Download: return by_link ? lib::plan_download_link(e, inv, 0) : lib::plan_download_file(e, inv, 0);
	case Act::What::InstallImage: return lib::plan_image_file(e, inv, 0);
	case Act::What::Install: return by_link ? lib::plan_install_link(e, inv, 0) : lib::plan_install_file(e, inv, 0);
	case Act::What::InstallAll: return lib::plan_install_all(e, inv);
	case Act::What::Retry: break;
	}
	return {};
}

// The user chose something that downloads or installs: confirm it first. An install is checked while its dialog is already up;
// `instead` is the download of the same files, offered when the PS5's side of installing is missing.
void ItemPanel::ask(const lib::Plan &plan, hui::ui::Feedback &fb, lib::Plan instead) {
	if (!plan.ok) {
		hub().start(plan);  // says why in a toast
		fb.play(Cue::error);
		return;
	}
	image_mode_ = false;
	plan_ = plan;
	chosen_folder_.clear();   // the service's default folder, until the picker chooses another
	instead_ = std::move(instead);
	if (plan.kind == lib::Plan::Kind::Install) {
		install_view_ = {};
		hub().begin_install(plan);
		follow_install();
	}
	confirm_open_ = true;
	confirm_focus_ = 0;
	fb.play(Cue::modal_open);
}

void ItemPanel::close_confirm() {
	++image_generation_;
	if (confirm_open_ && installing())
		hub().leave_install();   // what is being added goes on without the dialog
	confirm_open_ = false;
}

// What the install dialog says now. Kept when the run is over, for the frames in which the dialog fades.
void ItemPanel::follow_install() {
	const lib::InstallRun *run = hub().install();
	if (!run)
		return;
	InstallView v;
	const bool several = run->total() > 1;
	if (run->checking())
		v.status = several ? "Checking the packages..." : "Checking the package...";
	else if (run->adding())
		v.status = several ? "Adding the packages..." : "Adding the package...";
	if (run->stopped()) {
		v.notes = {run->result()};
		v.yes = "Try again";
		v.no = run->no_helper() && instead_.ok ? "Download instead" : "Cancel";
		v.can = v.bad = true;
	} else {
		v.notes = run->notes();
		v.can = run->ready();
		v.no = run->adding() ? "Close" : "Cancel";
		v.nothing = !run->checking() && !run->adding() && !run->ready();
		v.asks = run->asks();
	}
	if ((v.nothing && !install_view_.nothing) || (v.asks && !install_view_.asks))
		confirm_focus_ = 1;   // there is nothing to say yes to, or a yes that must not be given by a second press
	install_view_ = std::move(v);
}

// Task 8: the folder picker. It changes where `plan_` downloads to; the confirmation shows the new folder.
void ItemPanel::choose_destination() {
	picker_.open(chosen_folder_.empty() ? hub().folder() : chosen_folder_, "Download to");
}

// ---------- the pad ----------

bool ItemPanel::input(const SectionFrame &f) {
	free_text_ = strip_text(f.snapshot).space;

	// the details panel follows its entry; one that disappeared (a sign-out) closes it
	if (details_open_ && !hub().find(details_key_)) {
		close_confirm();
		details_open_ = false;
	}
	if (const lib::Entry *e = details_entry()) {
		inv_age_ += f.dt;
		if (inv_age_ > 0.2f) {
			inv_ = hub().inventory(*e);
			inv_age_ = 0.0f;
		}
		if (details_open_ && !inv_.known && !inv_.loading && inv_.error.empty())
			hub().load_inventory(*e);
	}

	// debrid-manager: Task 8. The folder picker sits above the confirmation: it takes the pad while it is open
	picker_.update(f);
	{
		std::string chosen;
		if (picker_.take_chosen(chosen) && !chosen.empty()) {
			if (space_picking_)
				hub().choose_space_folder(chosen);   // the rest of the selection goes there
			else
				chosen_folder_ = chosen;
			space_picking_ = false;
		}
		if (space_picking_ && !picker_.is_open())
			space_picking_ = false;   // closed without a folder: the question is asked again
	}
	// debrid-manager: smart space. The hub's question (a queue that did not fit) is shown by whichever screen with this panel is up
	const bool space_had_pad = space_.is_open();
	space_.update(f);
	if (!space_had_pad && !space_.visible() && !space_picking_ && !picker_.is_open()) {
		if (const SpaceOffer *offer = hub().space_offer()) {
			space_.open(*offer, hub().space_offer_title());
			context_.navigation.want_focus = true;
			f.feedback.play(Cue::modal_open);
		}
	}
	{
		const SpaceDialog::Answer answer = space_.take_answer();
		switch (answer.kind) {
		case SpaceDialog::Answer::Kind::Drive: hub().choose_space(answer.index); break;
		case SpaceDialog::Answer::Kind::Folder:
			space_picking_ = true;
			picker_.open(hub().folder(), "Download to");
			break;
		case SpaceDialog::Answer::Kind::Cancel: hub().dismiss_space(); break;
		case SpaceDialog::Answer::Kind::None: break;
		}
	}
	const bool above = picker_.is_open() || space_had_pad || space_.is_open();
	const bool mine = above || confirm_open_ || details_open_;
	if (f.focused && !above) {
		if (confirm_open_)
			input_confirm(f);
		else if (details_open_)
			input_details(f);
	}
	return mine;
}

void ItemPanel::input_details(const SectionFrame &f) {
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	const lib::Entry *e = hub().find(details_key_);
	if (!e) {
		details_open_ = false;
		return;
	}
	const std::vector<Act> acts = lib::library_actions(*e, inv_);
	const std::vector<Row> rows = rows_for(*e, inv_);
	const int n_rows = static_cast<int>(rows.size());
	action_ = std::clamp(action_, 0, std::max(0, static_cast<int>(acts.size()) - 1));
	if (file_ >= n_rows)
		file_ = n_rows - 1;

	const int before_file = file_, before_action = action_;
	switch (pad.nav) {
	case Direction::left:
		if (file_ < 0 && action_ > 0)
			action_--;
		break;
	case Direction::right:
		if (file_ < 0 && action_ + 1 < static_cast<int>(acts.size()))
			action_++;
		break;
	case Direction::down:
		if (file_ < 0) {
			if (n_rows > 0)
				file_ = 0;
		} else if (file_ + 1 < n_rows) {
			file_++;
		}
		break;
	case Direction::up:
		if (file_ >= 0)
			file_--;
		break;
	default: break;
	}
	if (file_ != before_file || action_ != before_action) {
		f.feedback.play(Cue::focus);
		if (file_ >= 0) {
			const PanelGeometry g = panel_geometry(*e);
			const float start = static_cast<float>(file_) * (kRowH + kRowGap);
			file_scroll_.reveal(start, start + kRowH, g.files.h, 10.0f, static_cast<float>(n_rows) * (kRowH + kRowGap) - kRowGap);
		}
	}

	if (pad.is_pressed(Action::confirm)) {
		if (file_ < 0) {
			if (acts.empty() || !acts[static_cast<size_t>(action_)].enabled) {
				if (!acts.empty() && inv_.loading)
					context_.toasts.push("The files are still loading.", ToastKind::Info, 3.0f);
				f.feedback.play(Cue::error);
				return;
			}
			const Act &a = acts[static_cast<size_t>(action_)];
			if (a.what == Act::What::Retry) {
				hub().load_inventory(*e, true);
				inv_ = hub().inventory(*e);
				inv_age_ = 0.0f;
				f.feedback.play(Cue::select);
			} else if (a.what == Act::What::InstallImage) {
				ask_image(lib::plan_image_file(*e, inv_, 0), f.feedback);
			} else {
				const Act::What instead = a.what == Act::What::Install ? Act::What::Download : Act::What::DownloadAll;
				ask(plan_for(*e, inv_, a.what), f.feedback, plan_for(*e, inv_, instead));
			}
		} else {
			const size_t i = static_cast<size_t>(file_);
			const lib::Plan download = rows[i].link ? lib::plan_download_link(*e, inv_, i) : lib::plan_download_file(*e, inv_, i);
			if (rows[i].image)
				ask_image(lib::plan_image_file(*e, inv_, i), f.feedback);
			else if (rows[i].pkg)
				ask(lib::plan_install_file(*e, inv_, i), f.feedback, download);
			else
				ask(download, f.feedback);
		}
	} else if (pad.is_pressed(Action::north) && file_ >= 0 && (rows[static_cast<size_t>(file_)].pkg || rows[static_cast<size_t>(file_)].image)) {
		ask(lib::plan_download_file(*e, inv_, static_cast<size_t>(file_)), f.feedback);
	}
}

// Disk images are the installed game. The picker only offers locations the service derives
// from mounted drives. It cannot change the default folder for ordinary downloads.
void ItemPanel::ask_image(lib::Plan plan, hui::ui::Feedback &fb) {
	if (!plan.ok || plan.jobs.size() != 1 || submitting_image_) {
		context_.toasts.push(submitting_image_ ? "An image is being queued." : plan.why, ToastKind::Error);
		fb.play(Cue::error);
		return;
	}
	plan_ = std::move(plan);
	drives_ = {};
	drive_ = -1;
	image_mode_ = confirm_open_ = true;
	++image_generation_;
	refresh_image_drives();
	fb.play(Cue::modal_open);
}

void ItemPanel::refresh_image_drives() {
	const unsigned generation = image_generation_;
	drives_pending_ = true;
	context_.results.submit(api::installs_destinations(true), [this, generation](const ActionResult &r) {
		if (generation != image_generation_ || !confirm_open_ || !image_mode_) return;
		drives_pending_ = false;
		drive_age_ = 0;
		auto next = r.reply.ok ? inst::parse_destinations(r.reply.json, true) : inst::Destinations{};
		next.known = true;
		if (next.drives.empty())
			next.error = !r.reply.error.empty() ? r.reply.error : !next.available ?
			             "Start ShadowMountPlus or Kraken Mount to register disk images." : "No writable drives available. Check the drive and mounter.";
		drive_ = inst::follow_drive(drives_, drive_, next);
		drives_ = std::move(next);
	});
}

bool ItemPanel::image_fits() const {
	if (drive_ < 0 || drive_ >= static_cast<int>(drives_.drives.size())) return false;
	const auto &drive = drives_.drives[drive_];
	return !drive.read_only && (drive.free < 0 || plan_.size <= 0 || plan_.size <= drive.free);
}

void ItemPanel::input_image(const SectionFrame &f) {
	if (submitting_image_ || drives_.drives.empty()) return;
	const auto nav = f.pad.nav;
	const int step = nav == hui::Direction::down ? 1 : nav == hui::Direction::up ? -1 : 0;
	const int next = step ? std::clamp(drive_ + step, 0, static_cast<int>(drives_.drives.size()) - 1) : drive_;
	if (next != drive_) {
		drive_ = next;
		f.feedback.play(Cue::focus);
	}
	if (!f.pad.is_pressed(hui::Action::confirm)) return;
	if (!image_fits()) {
		f.feedback.play(Cue::error);
		return;
	}
	auto job = plan_.jobs.front();
	job.folder = drives_.drives[drive_].path;
	submitting_image_ = true;
	const unsigned generation = image_generation_;
	context_.results.submit(api::install_image(job), [this, generation](const ActionResult &r) {
		submitting_image_ = false;
		if (r.reply.ok) {
			if (generation == image_generation_) close_confirm();
			context_.toasts.push("Image queued. Follow its progress in Downloads.", ToastKind::Success);
			context_.source.refresh();
		} else {
			context_.toasts.push(r.reply.error.empty() ? "Could not queue the image." : r.reply.error, ToastKind::Error, 6);
		}
	});
	f.feedback.play(Cue::launch);
}

void ItemPanel::draw_image(const SectionDraw &d) const {
	auto &list = d.overlay;
	const auto &k = tokens();
	const auto &fonts = context_.fonts;
	const int count = static_cast<int>(drives_.drives.size());
	const int visible = std::min(count, 5);
	const int start = std::clamp(drive_ - 2, 0, count - visible);
	const float height = 328.0f + 96.0f * std::max(1, visible);
	const Rect box{420, 520 - height / 2, 1080, height};
	const float x = box.x + 42, w = box.w - 84;
	const float a = util::shown(confirm_amount_);
	util::veil(list, a);
	util::push_panel(list, box, a, context_.reduced_motion);
	Painter paint(list, fonts, context_.glass_theme, d.glass_texture);
	util::glass_panel(list, paint, context_.glass_theme, box);
	util::panel_content(list, a);
	paint.heading("Install disk image", x, box.y + 65, 38, k.text);
	paint.body(plan_.size > 0 ? format_bytes(plan_.size) : "Size unknown", x + w, box.y + 63, 26, k.accent, Align::right);
	hui::ui::text(list, fonts.semibold, util::fitted(fonts.semibold, plan_.title, 28, w), x, box.y + 115, 28, k.text);
	hui::ui::paragraph(list, fonts.regular, "The image downloads directly to this drive. Your mounter adds it to the library after the download. Keep the drive connected to play.",
	                   x, box.y + 158, 25, w, 33, k.muted, 2);
	if (!count) {
		hui::ui::paragraph(list, fonts.semibold, drives_.known ? drives_.error : "Finding installation drives…",
		                   x, box.y + 278, 26, w, 34, drives_.known ? k.danger : k.muted, 3);
	}
	for (int i = start; i < start + visible; ++i) {
		const auto &drive = drives_.drives[i];
		const bool on = i == drive_;
		const Rect row{x, box.y + 222 + 96 * (i - start), w, 88};
		list.bordered_rect(row, 16, on ? k.accent.with_alpha(0.13f) : k.raised, on ? 3 : 1, on ? k.accent : k.line);
		hui::ui::text(list, fonts.semibold, drive.label, row.x + 24, row.y + 35, 26, on ? k.accent : k.text);
		paint.body(util::fitted(fonts.regular, drive.path, 24, w - 48), row.x + 24, row.y + 68, 24, k.muted);
		const bool full = drive.free >= 0 && plan_.size > drive.free;
		paint.body(drive.free < 0 ? "Space unknown" : format_free(drive.free), row.x + w - 24, row.y + 35, 25,
		           full ? k.danger : k.text, Align::right);
	}
	if (count) {
		const auto note = submitting_image_ ? "Queuing image…" : drive_ < 0 ? "Storage changed. Choose a drive with Up or Down." : image_fits() ? "Press Cross to install on the selected drive." : "Not enough space on this drive.";
		paint.body(note, x, box.y + height - 46, 25, image_fits() ? k.text : k.danger);
		if (drive_ >= 0) paint.body(std::to_string(drive_ + 1) + " / " + std::to_string(count), x + w, box.y + height - 46, 24, k.muted, Align::right);
	}
	list.pop_transform();
	list.pop_opacity();
}

void ItemPanel::input_confirm(const SectionFrame &f) {
	if (image_mode_) return input_image(f);
	using hui::Action;
	using hui::Direction;
	const hui::InputFrame &pad = f.pad;
	if (pad.nav == Direction::left && confirm_focus_ > 0) {
		confirm_focus_ = 0;
		f.feedback.play(Cue::focus);
	} else if (pad.nav == Direction::right && confirm_focus_ < 1) {
		confirm_focus_ = 1;
		f.feedback.play(Cue::focus);
	}
	if (kFolderPicker && pad.is_pressed(Action::west) && !installing())
		choose_destination();
	if (pad.is_pressed(Action::confirm) && installing()) {
		const lib::InstallRun *run = hub().install();
		if (confirm_focus_ == 1) {
			const bool download = run && run->stopped() && run->no_helper() && instead_.ok;
			close_confirm();
			if (download)
				ask(lib::Plan(instead_), f.feedback);
			else
				f.feedback.play(Cue::back);
		} else if (run && run->stopped()) {
			hub().retry_install();
			f.feedback.play(Cue::select);
		} else if (run && run->ready()) {
			hub().confirm_install();
			f.feedback.play(Cue::launch);
		} else {
			f.feedback.play(Cue::error);
		}
		return;
	}
	if (pad.is_pressed(Action::confirm)) {
		if (confirm_focus_ == 0) {
			hub().start(plan_, chosen_folder_);
			f.feedback.play(Cue::launch);
		} else {
			f.feedback.play(Cue::back);
		}
		confirm_open_ = false;
	}
}

// ---------- motion and hints ----------

void ItemPanel::animate(const SectionFrame &f) {
	if (confirm_open_ && image_mode_ && !drives_pending_ && !submitting_image_) {
		drive_age_ += f.dt;
		if (drive_age_ >= 2.0f) refresh_image_drives();
	}
	if (confirm_open_ && installing()) {
		follow_install();
		confirm_open_ = hub().install() != nullptr;   // all is added: the toast says so
	}

	// debrid-manager: Polish P2. Panels open on the theme's spring and close faster (Reduce motion: a plain fade), core/motion.hpp
	details_amount_.step(details_open_, f.dt, context_.reduced_motion);
	confirm_amount_.step(confirm_open_, f.dt, context_.reduced_motion);
	if (details_amount_ < 0.005f && !details_open_)
		details_amount_ = 0.0f;
	file_scroll_.update(f.dt);   // the list follows the focus
	if (context_.reduced_motion)
		file_scroll_.position.snap(file_scroll_.position.target);
	files_skeleton_.style.reduced_motion = context_.reduced_motion;
	files_skeleton_.update(f.dt);
	if (const lib::Entry *e = details_entry())
		files_skeleton_.set_bounds(panel_geometry(*e).files);
	build_hints();
}

void ItemPanel::build_hints() {
	hints_.clear();
	if (picker_.is_open()) {
		for (const Hint &h : picker_.hints())
			hints_.push_back(h);
		return;
	}
	if (space_.is_open()) {
		for (const Hint &h : space_.hints())
			hints_.push_back(h);
		return;
	}
	if (confirm_open_) {
		if (image_mode_) {
			if (drives_.drives.size() > 1 || (!drives_.drives.empty() && drive_ < 0)) hints_.push_back({Button::dpad, "Choose drive"});
			if (!submitting_image_ && image_fits()) hints_.push_back({Button::cross, "Install"});
			return;
		}
		if (!installing())
			hints_.push_back({Button::cross, "Start"});
		else if (confirm_focus_ == 1 || install_view_.can)
			hints_.push_back({Button::cross, confirm_focus_ == 1 ? install_view_.no : install_view_.yes});
		if (kFolderPicker && !installing())
			hints_.push_back({Button::square, "Choose folder"});
		return;
	}
	if (details_open_) {
		const lib::Entry *e = details_entry();
		if (!e)
			return;
		const std::vector<Act> acts = lib::library_actions(*e, inv_);
		if (file_ >= 0) {
			const std::vector<Row> rows = rows_for(*e, inv_);
			const bool pkg = static_cast<size_t>(file_) < rows.size() && (rows[file_].pkg || rows[file_].image);
			hints_.push_back({Button::cross, pkg ? "Install" : "Download"});
			if (pkg)
				hints_.push_back({Button::triangle, "Download"});
		} else if (!acts.empty()) {
			hints_.push_back({Button::cross, hint_of(acts[static_cast<size_t>(std::min<int>(action_, static_cast<int>(acts.size()) - 1))].what)});
		}
		hints_.push_back({Button::dpad, "Move"});
		return;
	}
}

// ---------- drawing ----------

void ItemPanel::draw(const SectionDraw &d) const {
	if (details_amount_ > 0.005f)
		draw_details(d);
	if (confirm_amount_ > 0.005f)
		draw_confirm(d);
	space_.draw(d);    // debrid-manager: smart space: the question of where the rest goes, above the confirmation
	picker_.draw(d);   // debrid-manager: Task 8: above the confirmation (and above that question)
}

void ItemPanel::draw_details(const SectionDraw &d) const {
	const lib::Entry *e = hub().find(details_key_);
	if (!e)
		return;
	const Tokens &k = tokens();
	const float a = util::shown(details_amount_);
	const PanelGeometry g = panel_geometry(*e);
	DrawList &list = d.overlay;
	if (!alongside_metadata_)
		list.rounded_rect({0.0f, 0.0f, util::kScreenW, util::kScreenH}, 0.0f, Color{0.02f, 0.025f, 0.03f, 0.5f * backing_alpha(a)});
	util::push_panel(list, g.panel, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	util::glass_panel(list, paint, context_.glass_theme, g.panel);
	util::panel_content(list, a);   // the backing leads, the content follows

	float y = g.panel.y + 28.0f + 32.0f;
	for (const std::string &line : g.title) {
		hui::ui::text(list, context_.fonts.semibold, line, g.panel.x + 32.0f, y, 32.0f, k.text);
		y += 40.0f;
	}
	std::string meta = item_meta(hub(), *e);
	if (inv_.known && inv_.total != lib::kUnknown && e->size == lib::kUnknown)
		meta = joined({format_bytes(inv_.total), lib::format_date(e->added, hub().month_first())});
	hui::ui::text(list, context_.fonts.regular, util::fitted(context_.fonts.regular, meta, 26.0f, kPanelW - 64.0f), g.panel.x + 32.0f, g.meta_baseline, 26.0f, k.muted);

	// the buttons
	const std::vector<Act> acts = lib::library_actions(*e, inv_);
	for (size_t i = 0; i < acts.size(); i++) {
		const Rect r = action_rect(g, i, acts);
		const bool on = file_ < 0 && static_cast<int>(i) == action_ && d.focused;
		lit_button(list, paint, r, acts[i].label, acts[i].primary ? ButtonKind::primary : ButtonKind::secondary, Look{on ? 1.0f : 0.0f, 0.0f, !acts[i].enabled});
	}

	// the files
	const std::vector<Row> rows = rows_for(*e, inv_);
	const bool multiple = lib::capabilities(*e).multiple;
	if (inv_.loading) {
		hui::ui::text(list, context_.fonts.semibold, "Loading the files...", g.panel.x + 32.0f, g.label_y, 24.0f, k.muted);
		hui::ui::Canvas canvas{list, context_.fonts, d.glass_texture, d.time};
		files_skeleton_.draw(canvas);
	} else if (!inv_.error.empty()) {
		hui::ui::paragraph(list, context_.fonts.regular, "The files could not be loaded: " + inv_.error, g.panel.x + 32.0f, g.label_y - 6.0f, 26.0f, kPanelW - 64.0f,
		                   36.0f, k.danger, 4);
	} else if (inv_.known && (multiple || !rows.empty())) {
		const std::string label = std::to_string(rows.size()) + (rows.size() == 1 ? " file" : " files");
		hui::ui::text(list, context_.fonts.semibold, label, g.panel.x + 32.0f, g.label_y, 24.0f, k.muted);
		list.push_clip(g.files);
		const float scroll = file_scroll_.offset();
		for (size_t i = 0; i < rows.size(); i++) {
			const Rect r{g.files.x, g.files.y + static_cast<float>(i) * (kRowH + kRowGap) - scroll, g.files.w, kRowH};
			if (r.y + r.h < g.files.y - 4.0f || r.y > g.files.y + g.files.h + 4.0f)
				continue;
			const bool on = static_cast<int>(i) == file_ && d.focused;
			if (on) {
				list.rounded_rect(r, 18.0f, k.accent.with_alpha(0.16f));
				list.bordered_rect(r, 18.0f, Color{0, 0, 0, 0}, 2.5f, k.accent);
			} else {
				list.rounded_rect(r, 18.0f, k.raised.with_alpha(0.55f));
			}
			float right = r.x + r.w - 22.0f;
			if (rows[i].size != lib::kUnknown) {
				const std::string size = format_bytes(rows[i].size);
				hui::ui::text(list, context_.fonts.regular, size, right, util::baseline(r.cy(), 24.0f), 24.0f, k.muted, Align::right);
				right -= context_.fonts.regular.measure(size, 24.0f) + 18.0f;
			}
			if (rows[i].pkg || rows[i].image) {
				const float w = item_chip(list, context_.fonts, right - (rows[i].image ? 102.0f : 70.0f), r.cy(), rows[i].image ? "IMAGE" : "PKG", k.accent);
				right -= w + 12.0f;
			}
			hui::ui::text(list, context_.fonts.semibold, util::fitted(context_.fonts.semibold, rows[i].label, 26.0f, right - r.x - 44.0f), r.x + 22.0f,
			              util::baseline(r.cy(), 26.0f), 26.0f, k.text);
		}
		list.pop_clip();
		const float content = static_cast<float>(rows.size()) * (kRowH + kRowGap) - kRowGap;
		if (content > g.files.h) {   // there is more than fits: where this is in it
			const float step = g.files.h / content;
			list.rounded_rect({g.panel.x + g.panel.w - 10.0f, g.files.y + scroll * step, 4.0f, g.files.h * step}, 2.0f, k.accent);
		}
	}
	list.pop_transform();
	list.pop_opacity();
}

void ItemPanel::draw_confirm(const SectionDraw &d) const {
	if (image_mode_) return draw_image(d);
	const Tokens &k = tokens();
	const float a = util::shown(confirm_amount_);
	DrawList &list = d.overlay;
	list.rounded_rect({0.0f, 0.0f, util::kScreenW, util::kScreenH}, 0.0f, Color{0.02f, 0.025f, 0.03f, 0.62f * backing_alpha(a)});
	const bool install = installing();
	const float w = 900.0f;
	const float inner = w - 80.0f;
	std::string heading;
	if (install)
		heading = plan_.files == 1 ? "Install on the PS5?" : "Install " + std::to_string(plan_.files) + " packages on the PS5?";
	else if (plan_.zip)
		heading = "Download as one ZIP?";
	else
		heading = plan_.files == 1 ? "Download this file?" : "Download " + std::to_string(plan_.files) + " files?";
	const std::vector<std::string> name_lines = wrap_name(context_.fonts.semibold, plan_.title, 28.0f, inner, 2);
	static const char *const kInstallCopy =
	    "The PS5 installs it while it downloads: no .pkg file is saved, only the installed game takes space. Progress shows in Install and on the PS5.";
	const std::vector<std::string> copy_lines = install ? context_.fonts.regular.font->wrap(kInstallCopy, 26.0f, inner) : std::vector<std::string>();
	// what the check found, above the copy: as many notes as fit, then how many more there are
	std::vector<std::string> note_lines;
	if (install) {
		constexpr size_t kMost = 9;
		const std::vector<std::string> &notes = install_view_.notes;
		for (size_t i = 0; i < notes.size(); i++) {
			const std::vector<std::string> lines = context_.fonts.semibold.font->wrap(notes[i], 26.0f, inner);
			if (i && note_lines.size() + lines.size() > kMost) {
				note_lines.push_back("And " + std::to_string(notes.size() - i) + " more.");
				break;
			}
			note_lines.insert(note_lines.end(), lines.begin(), lines.end());
		}
		if (!install_view_.status.empty())
			note_lines.push_back(install_view_.status);
	}
	const float notes_h = note_lines.empty() ? 0.0f : 10.0f + 36.0f * static_cast<float>(note_lines.size());
	const int info_lines = install ? 1 : (free_text_.empty() ? 2 : 3);
	// heading, the name, the facts (or the install copy), then the buttons
	const float h = 122.0f + 36.0f * static_cast<float>(name_lines.size()) + 6.0f + 40.0f * static_cast<float>(info_lines) +
	                notes_h + (install ? 6.0f + 36.0f * static_cast<float>(copy_lines.size()) : 0.0f) + 18.0f + 64.0f + 40.0f - 10.0f;
	const Rect r{(util::kScreenW - w) / 2.0f, (util::kScreenH - h) / 2.0f - 20.0f, w, h};
	util::push_panel(list, r, a, context_.reduced_motion);
	Painter paint(list, context_.fonts, context_.glass_theme, d.glass_texture);
	util::glass_panel(list, paint, context_.glass_theme, r);
	util::panel_content(list, a);   // the backing leads, the content follows
	const float x = r.x + 40.0f;
	hui::ui::text(list, context_.fonts.display, heading, x, r.y + 70.0f, 36.0f, k.text);
	float y = r.y + 122.0f;
	for (const std::string &part : name_lines) {
		hui::ui::text(list, context_.fonts.semibold, part, x, y, 28.0f, k.text);
		y += 36.0f;
	}
	y += 6.0f;
	auto line = [&](const char *name, const std::string &value) {
		hui::ui::text(list, context_.fonts.regular, name, x, y, 26.0f, k.muted);
		hui::ui::text(list, context_.fonts.semibold, util::fitted(context_.fonts.semibold, value, 26.0f, inner - 190.0f), x + 190.0f, y, 26.0f, k.text);
		y += 40.0f;
	};
	line("Size", plan_.size != lib::kUnknown ? format_bytes(plan_.size) : std::string("Not known yet"));
	if (install) {
		for (size_t i = 0; i < note_lines.size(); i++) {
			const bool status = i + 1 == note_lines.size() && !install_view_.status.empty();
			hui::ui::text(list, status ? context_.fonts.regular : context_.fonts.semibold, note_lines[i], x, y + 4.0f, 26.0f,
			              status ? k.accent : install_view_.bad || install_view_.nothing ? k.danger : k.text);
			y += 36.0f;
		}
		y += note_lines.empty() ? 6.0f : 16.0f;
		for (const std::string &part : copy_lines) {
			hui::ui::text(list, context_.fonts.regular, part, x, y, 26.0f, k.muted);
			y += 36.0f;
		}
	} else {
		line("Destination", !chosen_folder_.empty() ? chosen_folder_ : (hub().folder().empty() ? std::string("The default download folder") : hub().folder()));
		if (!free_text_.empty()) {
			std::string free = free_text_;
			if (free.size() > 5 && free.compare(free.size() - 5, 5, " free") == 0)
				free.resize(free.size() - 5);
			else if (const size_t at = free.find(" free after"); at != std::string::npos)
				free.erase(at, 5);   // "179 GB after downloads"
			line("Free space", free);
		}
	}
	const float by = r.y + r.h - 40.0f - 64.0f;
	const std::string go = install ? install_view_.yes : "Start", back = install ? install_view_.no : "Cancel";
	const float bw = 220.0f, back_w = std::max(bw, context_.fonts.semibold.measure(back, 28.0f) + 64.0f);
	lit_button(list, paint, {x, by, bw, 64.0f}, go, ButtonKind::primary, Look{confirm_focus_ == 0 ? 1.0f : 0.0f, 0.0f, install && !install_view_.can});
	lit_button(list, paint, {x + bw + 20.0f, by, back_w, 64.0f}, back, ButtonKind::secondary, Look{confirm_focus_ == 1 ? 1.0f : 0.0f, 0.0f, false});
	list.pop_transform();
	list.pop_opacity();
}

} // namespace dm::ui
