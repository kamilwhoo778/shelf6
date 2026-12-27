// The Install section's model: the service's answer as items, the words and the buttons, the order and the counts, the
// ShadowMountPlus banner, the drives and their room, "Ready to install" once per download, the refusals (a confirmation, the base
// game first, a plain message) and the flow that answers them, and the picture cache (decoding, uploading, revisions, limits).
#include "check.hpp"
#include "fixture_service.hpp"
#include "image_cache.hpp"
#include "installs.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <sstream>
#include <thread>

using namespace dm;
using namespace dm::inst;

namespace {

std::string fixture_dir() {
	const char *dir = std::getenv("DM_FIXTURES");
	return dir ? dir : ".";
}

std::string fixture(const std::string &name) {
	std::ifstream file(fixture_dir() + "/" + name, std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

json::Value parse(const std::string &text) {
	json::ParseResult r = json::parse(text);
	if (!r.ok) {
		std::printf("  bad JSON: %s\n", r.error.c_str());
		check::failures()++;
	}
	return r.value;
}

Installs ready() { return parse_installs(parse(fixture("installs-ready.json"))); }

const Item *find(const Installs &installs, const std::string &name) {
	for (const Item &it : installs.items)
		if (it.name == name)
			return &it;
	return nullptr;
}

Reply refusal_reply(int status, const std::string &body) {
	HttpResponse r;
	r.status = status;
	r.body = body;
	r.connected = true;
	return interpret(r);
}

} // namespace

TEST(parses_the_services_installs_answer) {
	const Installs in = ready();
	CHECK(in.known);
	CHECK_EQ(in.items.size(), 9u);
	CHECK(in.smp.known && in.smp.available && in.smp.pkg_install && in.smp.install_game_source);
	CHECK_EQ(in.smp.version, "1.7");
	CHECK(in.settings.delete_after_install);
	CHECK(!in.settings.auto_install);
	CHECK_EQ(in.settings.install_destination, "/mnt/usb0/homebrew");
	// queue and current are null until the service has asked ShadowMountPlus
	CHECK(!in.queue.known);
	CHECK(!in.current.known);
	const Item *tidal = find(in, "Tidal.Vault");
	CHECK(tidal != nullptr);
	if (tidal) {
		CHECK(tidal->source == Source::Folder);
		CHECK(tidal->kind == Kind::Base);
		CHECK_EQ(tidal->title_id, "PPSA90102");
		CHECK_EQ(tidal->title_name, "Tidal Vault");
		CHECK(tidal->has_icon);
		CHECK(tidal->state == State::Ready);
		CHECK(tidal->can_install);
		CHECK_EQ(tidal->job_id, 21);
	}
	const Item *dlc = find(in, "Lantern.Keeper.Frost.Pack.pkg");
	CHECK(dlc && dlc->kind == Kind::Dlc && dlc->base_missing && !dlc->base_path.empty());
	CHECK(find(in, "Paper.Comet.exfat")->source == Source::Image);
	// the queue and the current job of a running install
	const Installs run = parse_installs(parse(fixture("installs-progress.json")));
	CHECK(run.queue.known && run.queue.running);
	CHECK_EQ(run.queue.entries.size(), 3u);
	CHECK_EQ(run.queue.total, 3);
	CHECK(run.current.known && run.current.active && run.current.cancellable);
	CHECK_EQ(run.current.percent, 42);
	CHECK_EQ(run.installing, 1);
	// not an object: nothing known
	CHECK(!parse_installs(json::Value()).known);
}

TEST(a_missing_can_install_means_it_can_be_installed) {
	const Installs in = parse_installs(parse("{\"ok\":true,\"items\":[{\"path\":\"/a/b.pkg\",\"name\":\"b.pkg\",\"source_type\":\"pkg\",\"state\":\"ready\"}]}"));
	CHECK_EQ(in.items.size(), 1u);
	CHECK(in.items[0].can_install);
	CHECK(in.items[0].kind == Kind::Unknown);
}

TEST(titles_and_labels) {
	const Installs in = ready();
	CHECK_EQ(title_of(*find(in, "Tidal.Vault")), "Tidal Vault");
	// an image has no title: its file name, without the extension, with spaces for dots
	CHECK_EQ(title_of(*find(in, "Paper.Comet.exfat")), "Paper Comet");
	CHECK_EQ(kind_label(*find(in, "Lantern.Keeper.pkg")), "Base game");
	CHECK_EQ(kind_label(*find(in, "Lantern.Keeper.Update.pkg")), "Patch");
	CHECK_EQ(kind_label(*find(in, "Lantern.Keeper.Frost.Pack.pkg")), "DLC");
	CHECK_EQ(kind_label(*find(in, "Paper.Comet.exfat")), "Disk image");
	CHECK_EQ(kind_label(*find(in, "Tidal.Vault")), "Game folder");
	Item unknown;
	unknown.name = "x.pkg";
	CHECK_EQ(kind_label(unknown), "Package");
	CHECK_EQ(meta_line(*find(in, "Lantern.Keeper.pkg")), "Base game  \xC2\xB7  01.000.000  \xC2\xB7  18.6 GB");
	CHECK_EQ(meta_line(unknown), "Package");
}

TEST(the_words_for_each_state) {
	const Installs in = ready();
	Words w = words_of(*find(in, "Lantern.Keeper.pkg"), -1.0);
	CHECK_EQ(w.chip, "Ready");
	CHECK_EQ(w.detail, "Ready to install");
	w = words_of(*find(in, "Tidal.Vault"), -1.0);
	CHECK_EQ(w.detail, "Ready to add to your library");
	// already installed
	w = words_of(*find(in, "Ember.Frontier.pkg"), -1.0);
	CHECK_EQ(w.chip, "Installed");
	CHECK(w.tone == Tone::Good);
	CHECK_EQ(w.detail, "Version 01.003.000 is already installed");
	// failed: the service's own sentence
	w = words_of(*find(in, "Hollow.Crown.pkg"), -1.0);
	CHECK_EQ(w.chip, "Failed");
	CHECK(w.tone == Tone::Bad);
	CHECK_EQ(w.detail, "The console's installer could not read the package.");
	CHECK(!w.hint.empty());
	// cleaned up, and kept with the reason
	w = words_of(*find(in, "Nightfall.Loop.pkg"), -1.0);
	CHECK_EQ(w.chip, "Cleaned up");
	CHECK_EQ(w.detail, "Installed and cleaned up");
	w = words_of(*find(in, "Neon.District"), -1.0);
	CHECK_EQ(w.chip, "Installed");
	CHECK_EQ(w.detail, "Installed, files kept: ShadowMountPlus runs it from the downloaded files.");
	// a patch or DLC without its base
	w = words_of(*find(in, "Lantern.Keeper.Frost.Pack.pkg"), -1.0);
	CHECK_EQ(w.chip, "Needs the base game");
	CHECK(w.tone == Tone::Warning);
	CHECK_EQ(w.detail, "The base game is not installed.");
	// running: with and without a percent
	Item running = *find(in, "Lantern.Keeper.pkg");
	running.state = State::Installing;
	CHECK_EQ(words_of(running, 0.42).chip, "Installing 42%");
	CHECK_EQ(words_of(running, -1.0).chip, "Installing");
	running.state = State::Queued;
	CHECK_EQ(words_of(running, -1.0).chip, "Waiting");
	running.state = State::Starting;
	CHECK_EQ(words_of(running, -1.0).chip, "Starting");
	// cleanup pending / kept without a reason
	Item pending = *find(in, "Ember.Frontier.pkg");
	pending.state = State::Installed;
	pending.cleanup = Cleanup::Pending;
	CHECK_EQ(words_of(pending, -1.0).detail, "Installed. Checking before the files are removed");
	pending.cleanup = Cleanup::Kept;
	pending.kept_reason.clear();
	CHECK_EQ(words_of(pending, -1.0).detail, "Installed, files kept");
}

TEST(without_shadowmountplus_a_folder_says_what_it_needs) {
	const Installs in = parse_installs(parse(fixture("installs-no-smp.json")));
	const Item *folder = find(in, "Tidal.Vault");
	CHECK(folder && !folder->can_install);
	const Words w = words_of(*folder, -1.0);
	CHECK_EQ(w.chip, "Needs a mounter");
	CHECK_EQ(w.detail, "Game folders and images need ShadowMountPlus or Kraken Mount.");
	const Action a = action_for(*folder);
	CHECK(!a.enabled);
	CHECK_EQ(a.reason, "Game folders and images need ShadowMountPlus or Kraken Mount.");
	// a package without ShadowMountPlus goes through the console's installer: it can be installed
	const Item *pkg = find(in, "Lantern.Keeper.pkg");
	CHECK(pkg && pkg->can_install && pkg->kind == Kind::Base);
	CHECK(action_for(*pkg).enabled);
}

TEST(a_package_read_from_its_header_shows_its_kind_and_version_without_shadowmountplus) {
	// the daemon reads the .pkg header itself (classified_by "package header"): title, kind and version are there with no ShadowMountPlus
	const Installs in = parse_installs(parse(fixture("installs-no-smp.json")));
	const Item *base = find(in, "Lantern.Keeper.pkg");
	const Item *patch = find(in, "Lantern.Keeper.Update.pkg");
	CHECK(base && patch);
	CHECK_EQ(title_of(*patch), "Lantern Keeper");
	CHECK_EQ(kind_label(*patch), "Patch");
	CHECK_EQ(meta_line(*base), "Base game  \xC2\xB7  01.000.000  \xC2\xB7  18.6 GB");
	CHECK_EQ(meta_line(*patch), "Patch  \xC2\xB7  01.002.000  \xC2\xB7  2.1 GB");
	// the generic word is only for a package whose kind is not known (a file name was all there was)
	Item bare = *base;
	bare.kind = Kind::Unknown;
	bare.version.clear();
	CHECK_EQ(meta_line(bare), "Package  \xC2\xB7  18.6 GB");
	Item no_size = bare;
	no_size.size = 0;
	CHECK_EQ(meta_line(no_size), "Package");
	for (const Item &it : in.items)
		if (it.source == Source::Pkg)
			CHECK(it.kind != Kind::Unknown && !it.version.empty());
}

TEST(what_the_button_does) {
	const Installs in = ready();
	Action a = action_for(*find(in, "Lantern.Keeper.pkg"));
	CHECK(a.kind == ActionKind::Install);
	CHECK_EQ(a.label, "Install");
	CHECK(!a.needs_destination());
	a = action_for(*find(in, "Tidal.Vault"));
	CHECK(a.kind == ActionKind::AddToLibrary);
	CHECK_EQ(a.label, "Add to library");
	CHECK(a.needs_destination());
	a = action_for(*find(in, "Paper.Comet.exfat"));
	CHECK(a.kind == ActionKind::AddToLibrary);
	// installed: again (the service asks to confirm)
	a = action_for(*find(in, "Ember.Frontier.pkg"));
	CHECK(a.kind == ActionKind::InstallAgain);
	CHECK_EQ(a.label, "Install again");
	a = action_for(*find(in, "Neon.District"));
	CHECK(a.kind == ActionKind::AddAgain);
	CHECK(a.needs_destination());
	// failed: retry
	a = action_for(*find(in, "Hollow.Crown.pkg"));
	CHECK(a.kind == ActionKind::Retry);
	CHECK_EQ(a.label, "Retry");
	// cleaned up: nothing, and why
	a = action_for(*find(in, "Nightfall.Loop.pkg"));
	CHECK(a.kind == ActionKind::None);
	CHECK(!a.reason.empty());
	// running: cancel
	Item q = *find(in, "Lantern.Keeper.pkg");
	q.state = State::Queued;
	a = action_for(q);
	CHECK(a.kind == ActionKind::Cancel);
	CHECK_EQ(a.label, "Cancel install");
	q.state = State::Installing;
	CHECK(action_for(q).kind == ActionKind::Cancel);
}

TEST(a_removed_item_is_cleaned_up_and_cannot_be_installed_again) {
	Item it;
	it.name = "x.pkg";
	it.state = State::Installed;
	it.deleted_after_install = true;
	CHECK(it.removed());
	CHECK(action_for(it).kind == ActionKind::None);
	CHECK_EQ(words_of(it, -1.0).detail, "Installed and cleaned up");
	Item by_cleanup;
	by_cleanup.cleanup = Cleanup::Deleted;
	CHECK(by_cleanup.removed());
}

TEST(the_list_is_ordered_for_the_screen_and_counted) {
	const Installs in = parse_installs(parse(fixture("installs-progress.json")));
	const std::vector<Item> list = ordered(in.items);
	CHECK_EQ(list.size(), 6u);
	CHECK(list[0].state == State::Installing);
	CHECK(list[1].state == State::Queued && list[2].state == State::Queued);
	CHECK(list[3].state == State::Ready && list[4].state == State::Ready);
	CHECK(list.back().removed());   // cleaned up last
	const Counts c = counts_of(in.items);
	CHECK_EQ(c.total, 6);
	CHECK_EQ(c.busy, 3);
	CHECK_EQ(c.ready, 2);
	CHECK_EQ(c.installed, 1);
	CHECK_EQ(c.failed, 0);
	CHECK_EQ(c.running, 1);
	CHECK_EQ(c.waiting, 2);
	CHECK_EQ(status_line(c), "2 ready to install  \xC2\xB7  1 installing  \xC2\xB7  2 waiting");

	// everything the service listed: the folder, the base, the patch, the DLC (it can go in with its base first) and the image are
	// ready; one failed; the installed one, the cleaned-up one and the one kept in place are installed
	const Installs all = ready();
	const Counts a = counts_of(all.items);
	CHECK_EQ(a.total, 9);
	CHECK_EQ(a.ready, 4);
	CHECK_EQ(a.needs_base, 1);   // the DLC: counted on its own, not as ready
	CHECK_EQ(a.failed, 1);
	CHECK_EQ(a.installed, 3);
	CHECK_EQ(a.busy, 0);
}

TEST(the_status_line_in_each_case) {
	Counts c;
	CHECK_EQ(status_line(c), "Nothing to install");
	c.installed = 2;
	CHECK_EQ(status_line(c), "Everything is installed");
	c.failed = 1;
	CHECK_EQ(status_line(c), "1 failed");
	c.ready = 3;
	c.running = 1;
	c.waiting = 2;
	CHECK_EQ(status_line(c), "3 ready to install  \xC2\xB7  1 installing  \xC2\xB7  2 waiting  \xC2\xB7  1 failed");
	c.needs_base = 1;
	CHECK_EQ(status_line(c), "3 ready to install  \xC2\xB7  1 installing  \xC2\xB7  2 waiting  \xC2\xB7  1 needs its base game  \xC2\xB7  1 failed");
	c.needs_base = 2;
	CHECK(status_line(c).find("2 need their base game") != std::string::npos);
}

TEST(the_status_line_counts_stream_installs_too) {
	const auto stream = [](const char *state) {
		return dl::install_item(parse(std::string("{\"id\":\"x\",\"kind\":\"rd\",\"name\":\"n\",\"install\":\"") + state + "\"}"));
	};
	Counts c;
	c.ready = 2;
	c.busy = c.running = 1;
	const Counts sum = with_streams(c, {stream("installing"), stream("finishing"), stream("starting"), stream("waiting"), stream("needs_answer"), stream("held"),
	                                    stream("failed"), stream("installed"), stream("unconfirmed"), stream("stopped")});
	CHECK_EQ(status_line(sum), "2 ready to install  \xC2\xB7  4 installing  \xC2\xB7  1 waiting  \xC2\xB7  1 needs your answer  \xC2\xB7  1 needs its base game  \xC2\xB7  1 failed");
	CHECK_EQ(sum.installed, 1);
	// the strip and its Cancel are about the downloaded ones: their number stays apart
	CHECK_EQ(c.busy, 1);
	CHECK_EQ(status_line(with_streams(Counts(), {stream("needs_answer"), stream("needs_answer")})), "2 need your answer");
	CHECK_EQ(status_line(with_streams(Counts(), {stream("installed")})), "Everything is installed");
	CHECK_EQ(status_line(with_streams(Counts(), {})), "Nothing to install");
}

TEST(the_status_strip_and_the_sections_header_count_installs_the_same_way) {
	const Installs in = parse_installs(parse(fixture("installs-progress.json")));
	const Counts c = counts_of(in.items);
	const InstallActivity act = activity_of(c);
	CHECK_EQ(act.running, 1);
	CHECK_EQ(act.waiting, 2);
	CHECK_EQ(c.busy, act.running + act.waiting);
	// the header says it one way, the strip another, from the same numbers
	CHECK(status_line(c).find("1 installing  \xC2\xB7  2 waiting") != std::string::npos);
	CHECK_EQ(install_activity_text(act), "Installing 1  \xC2\xB7  2 waiting");
	// the strip: with no downloads it is the installs alone, never "No active transfers"
	Snapshot s;
	s.daemon.state = DaemonState::Connected;
	StripText t = strip_text(s);
	CHECK_EQ(t.transfers, "No active transfers");
	CHECK(!t.transfers_active);
	t = strip_text(s, act);
	CHECK_EQ(t.transfers, "Installing 1  \xC2\xB7  2 waiting");
	CHECK(t.transfers_active);
	// only waiting, and only running
	CHECK_EQ(strip_text(s, InstallActivity{0, 3}).transfers, "3 waiting");
	CHECK_EQ(strip_text(s, InstallActivity{1, 0}).transfers, "Installing 1");
	// together with downloads: the downloads' words first
	s.summary.active = 2;
	s.summary.speed = 50ll * 1024 * 1024;
	CHECK_EQ(strip_text(s, act).transfers, "2 active, 50.0 MB/s  \xC2\xB7  Installing 1  \xC2\xB7  2 waiting");
	// nothing installing: unchanged
	CHECK_EQ(strip_text(s, InstallActivity{}).transfers, "2 active, 50.0 MB/s");
	// an install that finished stops counting
	Installs done = in;
	for (Item &it : done.items)
		if (it.busy())
			it.state = State::Installed;
	CHECK(!activity_of(counts_of(done.items)).any());
}

TEST(the_progress_of_an_install) {
	Installs in = parse_installs(parse(fixture("installs-progress.json")));
	const Item &running = in.items[0];
	CHECK(running.state == State::Installing);
	// the item's own progress
	const double f = fraction_of(in, running);
	CHECK(f > 0.41 && f < 0.43);
	// without it: the service's current job when it is this one
	Item bare = running;
	bare.done = bare.total = 0;
	const double g = fraction_of(in, bare);
	CHECK(g > 0.419 && g < 0.421);
	in.current.title_id = "PPSA90999";
	CHECK(fraction_of(in, bare) < 0.0);
	// not running: no fraction
	Item idle = running;
	idle.state = State::Ready;
	CHECK(fraction_of(in, idle) < 0.0);
}

TEST(kraken_uses_the_console_queue_and_can_defer_registration) {
	const Installs in = parse_installs(parse(R"({"smp":{"mounter":"kraken","available":true,"version":"0.6.3","pkg_install":false,"install_game_source":true}})"));
	CHECK(in.smp.kraken);
	CHECK_EQ(in.smp.version, "0.6.3");
	CHECK(!banner_of(in.smp, true).show);
	CHECK_EQ(smp_requirement(in.smp, 2), "");
	Item it = parse_item(parse(R"({"state":"installing","via":"kraken","source_type":"image","note":"Close Debrid Manager to scan."})"));
	CHECK_EQ(words_of(it, 1.0).chip, "Registering");
	CHECK_EQ(words_of(it, 1.0).detail, it.note);
	CHECK(action_for(it).kind == ActionKind::None);
}

TEST(the_shadowmountplus_banner) {
	Installs in = ready();
	CHECK(!banner_of(in.smp, true).show);
	// missing: provisional on the first answer, said once settled
	const Installs none = parse_installs(parse(fixture("installs-no-smp.json")));
	CHECK(!banner_of(none.smp, false).show);
	Banner b = banner_of(none.smp, true);
	CHECK(b.show && b.problem);
	CHECK_EQ(b.title, "No mounter found");
	CHECK(b.body.find("console's installer") != std::string::npos);
	CHECK(b.body.find("game folders and images") != std::string::npos || b.body.find("Game folders and images") != std::string::npos);
	// limited: what is missing
	Smp limited = in.smp;
	limited.pkg_install = false;
	b = banner_of(limited, false);
	CHECK(b.show && !b.problem);
	CHECK_EQ(b.title, "This ShadowMountPlus cannot install packages");
	CHECK(b.body.find("Version 1.7") != std::string::npos);
	limited.pkg_install = true;
	limited.install_game_source = false;
	CHECK_EQ(banner_of(limited, true).title, "This ShadowMountPlus cannot add game folders and images");
	limited.pkg_install = false;
	CHECK_EQ(banner_of(limited, true).title, "This ShadowMountPlus cannot install anything from here");
	// nothing known yet: nothing said
	CHECK(!banner_of(Smp(), true).show);
}

TEST(the_drives_and_their_room) {
	const Destinations d = parse_destinations(parse(fixture("installs-destinations.json")));
	CHECK(d.known && d.available);
	CHECK_EQ(d.drives.size(), 3u);
	CHECK_EQ(d.drives[0].label, "Internal storage");
	CHECK_EQ(d.drives[0].path, "/data/homebrew");
	CHECK(d.drives[1].exists);
	CHECK(!d.drives[2].exists);
	// the last choice is preselected
	CHECK_EQ(d.selected, "/mnt/usb0/homebrew");
	CHECK_EQ(selected_index(d), 1);
	Destinations gone = d;
	gone.selected = "/mnt/usb7/homebrew";
	CHECK_EQ(selected_index(gone), 0);
	// the service's rule: size, 5 % more and 1 GiB
	const int64_t gib = int64_t(1) << 30;
	CHECK_EQ(room_needed(20 * gib), 20 * gib + gib + gib);
	CHECK(fits(d.drives[1], 36 * gib));
	CHECK(!fits(d.drives[2], 36 * gib));   // 23 GB free
	CHECK(fits(d.drives[2], 20 * gib));
	Drive ro = d.drives[0];
	ro.read_only = true;
	CHECK(!fits(ro, 1));
	CHECK(!parse_destinations(json::Value()).known);
}

TEST(ready_to_install_is_said_once_per_download) {
	ReadyWatcher w;
	Installs in = ready();
	// a download nobody expected says nothing
	CHECK(w.observe(in, 1000).empty());
	w.expect(22, 1000);
	CHECK(w.waiting());
	// its items are not there yet: still waiting
	Installs empty;
	empty.known = true;
	CHECK(w.observe(empty, 2000).empty());
	CHECK(w.waiting());
	// they came: one message, and no more
	std::vector<std::string> said = w.observe(in, 3000);
	CHECK_EQ(said.size(), 1u);
	if (!said.empty())
		CHECK_EQ(said[0], "Lantern Keeper and 2 more are ready to install.");
	CHECK(!w.waiting());
	CHECK(w.observe(in, 4000).empty());
	w.expect(22, 5000);   // the same download again: told already
	CHECK(!w.waiting());
	// one item: its title
	w.expect(21, 5000);
	said = w.observe(in, 6000);
	CHECK_EQ(said.size(), 1u);
	if (!said.empty())
		CHECK_EQ(said[0], "Tidal Vault is ready to install.");
	// a download whose items are installed or being installed already says nothing
	w.expect(24, 7000);
	CHECK(w.observe(in, 8000).empty());
	CHECK(!w.waiting());
	// one with no items at all gives up after the wait
	w.expect(99, 10000);
	CHECK(w.observe(in, 11000).empty());
	CHECK(w.waiting());
	CHECK(w.observe(in, 10000 + ReadyWatcher::kWaitMs).empty());
	CHECK(!w.waiting());
}

TEST(the_installs_monitor_parses_once_per_answer) {
	InstallsMonitor m;
	Snapshot s;
	CHECK(!m.observe(s));
	s.installs.value = parse(fixture("installs-ready.json"));
	s.installs.at_ms = 5000;
	s.installs_answers = 1;
	CHECK(m.observe(s));
	CHECK_EQ(m.value().items.size(), 9u);
	CHECK_EQ(m.revision(), 1u);
	CHECK(!m.observe(s));   // the same answer
	s.installs.at_ms = 6000;
	s.installs_answers = 2;
	CHECK(m.observe(s));
	CHECK_EQ(m.revision(), 2u);
	CHECK_EQ(m.items_of_job(22).size(), 3u);
	CHECK(m.job_installable(22));
	CHECK(!m.job_installable(27));   // cleaned up
	CHECK(!m.job_installable(1000));
}

TEST(a_refusal_is_read_from_the_services_answer) {
	Reply ok;
	ok.ok = true;
	CHECK(refusal_of(ok).kind == Refusal::Kind::None);

	Refusal r = refusal_of(refusal_reply(409, "{\"ok\":false,\"error\":\"Already installed.\",\"code\":\"already_installed\",\"needs_confirmation\":true,\"offer_base_first\":false,\"base_path\":\"\"}"));
	CHECK(r.kind == Refusal::Kind::Confirm);
	CHECK_EQ(r.sentence, "Already installed.");
	CHECK_EQ(r.code, "already_installed");

	r = refusal_of(refusal_reply(409, "{\"ok\":false,\"error\":\"The base game is not installed.\",\"code\":\"base_missing\",\"needs_confirmation\":false,\"offer_base_first\":true,\"base_path\":\"/data/x/base.pkg\"}"));
	CHECK(r.kind == Refusal::Kind::BaseFirst);
	CHECK_EQ(r.base_path, "/data/x/base.pkg");

	r = refusal_of(refusal_reply(507, "{\"ok\":false,\"error\":\"There is not enough room on the console to install this. It needs about 3.0 GB and 2.1 GB is free.\",\"code\":\"space\",\"needs_confirmation\":false,\"offer_base_first\":false}"));
	CHECK(r.kind == Refusal::Kind::Message);
	CHECK_EQ(r.code, "space");
	CHECK(r.sentence.find("It needs about 3.0 GB") != std::string::npos);

	// an answer that is not JSON still gives a sentence
	r = refusal_of(refusal_reply(502, "<html>"));
	CHECK(r.kind == Refusal::Kind::Message);
	CHECK(!r.sentence.empty());

	// nobody answered
	Reply down;
	down.unreachable = true;
	r = refusal_of(down);
	CHECK_EQ(r.sentence, "The Debrid Manager service did not answer.");
}

namespace {

struct Rig {
	std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(fixture_dir());
	std::shared_ptr<FixedSource> source;
	std::unique_ptr<ResultRouter> router;
	ToastQueue toasts;
	std::unique_ptr<InstallFlow> flow;

	Rig() {
		Snapshot s;
		s.seq = 1;
		s.daemon.state = DaemonState::Connected;
		source = std::make_shared<FixedSource>(s);
		auto svc = service;
		source->respond([svc](const Request &r) { return (*svc)(r); });
		router = std::make_unique<ResultRouter>(*source);
		flow = std::make_unique<InstallFlow>(*router, toasts);
	}
	void settle(int steps = 6) {
		for (int i = 0; i < steps; i++) {
			source->tick(0.2);
			router->pump();
		}
	}
	// the form of the n-th request to this route, as "a=b&c=d"
	std::string form_of(const std::string &route, size_t n = 0) const {
		size_t seen = 0;
		for (const Request &r : source->submitted)
			if (r.path == route && seen++ == n)
				return encode_form(r.form);
		return "(none)";
	}
	size_t count(const std::string &route) const {
		size_t n = 0;
		for (const Request &r : source->submitted)
			if (r.path == route)
				n++;
		return n;
	}
};

const char *kConfirmBody = "{\"ok\":false,\"error\":\"A newer version 01.010.000 is already installed. Installing this older one needs your confirmation.\","
                           "\"code\":\"older\",\"needs_confirmation\":true,\"offer_base_first\":false,\"base_path\":\"\"}";
const char *kBaseBody = "{\"ok\":false,\"error\":\"The base game is not installed.\",\"code\":\"base_missing\",\"needs_confirmation\":false,"
                        "\"offer_base_first\":true,\"base_path\":\"/data/debrid-manager/downloads/Lantern.Keeper/Lantern.Keeper.pkg\"}";

} // namespace

TEST(an_accepted_install_sends_the_path_and_the_destination_for_a_folder) {
	Rig rig;
	const Installs in = ready();
	rig.flow->add(*find(in, "Tidal.Vault"), "/mnt/usb0/homebrew");
	rig.settle();
	CHECK_EQ(rig.count("installs/add"), 1u);
	CHECK_EQ(rig.form_of("installs/add"), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FTidal.Vault.Rift.Keeper%2FTidal.Vault&destination=%2Fmnt%2Fusb0%2Fhomebrew");
	CHECK(rig.flow->take_accepted());
	CHECK(!rig.flow->take_accepted());
	CHECK(!rig.flow->prompt().open);
	CHECK(rig.toasts.empty());
	// a package carries no destination
	rig.flow->add(*find(in, "Lantern.Keeper.pkg"), "/mnt/usb0/homebrew");
	rig.settle();
	CHECK_EQ(rig.form_of("installs/add", 1), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FLantern.Keeper%2FLantern.Keeper.pkg");
}

TEST(a_guard_that_wants_confirmation_asks_and_resends_with_confirm) {
	Rig rig;
	rig.service->body("installs/add", kConfirmBody, 409);
	const Installs in = ready();
	rig.flow->add(*find(in, "Ember.Frontier.pkg"), "");
	rig.settle();
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().heading, "Install an older version?");
	CHECK_EQ(rig.flow->prompt().body, "A newer version 01.010.000 is already installed. Installing this older one needs your confirmation.");
	CHECK_EQ(rig.flow->prompt().yes, "Install");
	CHECK_EQ(rig.flow->prompt().no, "Cancel");
	CHECK(rig.toasts.empty());   // a question, not a toast
	CHECK(!rig.flow->take_accepted());
	// yes: the same request again with confirm=1
	rig.service = std::make_shared<FixtureService>(fixture_dir());   // (the next answer is the plain one)
	auto svc = rig.service;
	rig.source->respond([svc](const Request &r) { return (*svc)(r); });
	rig.flow->answer(true);
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/add"), 2u);
	CHECK_EQ(rig.form_of("installs/add", 1), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FEmber.Frontier%2FEmber.Frontier.pkg&confirm=1");
	CHECK(rig.flow->take_accepted());
}

TEST(saying_no_to_the_question_sends_nothing) {
	Rig rig;
	rig.service->body("installs/add", kConfirmBody, 409);
	const Installs in = ready();
	rig.flow->add(*find(in, "Ember.Frontier.pkg"), "");
	rig.settle();
	CHECK(rig.flow->prompt().open);
	rig.flow->answer(false);
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/add"), 1u);
	CHECK(!rig.flow->take_accepted());
}

TEST(install_automatically_says_it_needs_shadowmountplus_when_it_is_not_there) {
	Smp unknown;   // nothing read yet
	CHECK_EQ(smp_requirement(unknown, 0), "");
	Smp missing;
	missing.known = true;
	missing.available = false;
	CHECK_EQ(smp_requirement(missing, 1), "");   // the first answer after the title starts is provisional
	CHECK_EQ(smp_requirement(missing, 2), "Needs a mounter");
	Smp old;
	old.known = true;
	old.available = true;
	old.pkg_install = false;
	CHECK_EQ(smp_requirement(old, 1), "Needs a newer ShadowMountPlus");
	Smp fine;
	fine.known = true;
	fine.available = true;
	fine.pkg_install = true;
	CHECK_EQ(smp_requirement(fine, 5), "");
	// the fixture of a console without it
	const Installs none = parse_installs(parse(fixture("installs-no-smp.json")));
	CHECK_EQ(smp_requirement(none.smp, 3), "Needs a mounter");
	CHECK_EQ(smp_requirement(ready().smp, 3), "");
}

TEST(cancel_all_asks_first_and_the_safe_answer_sends_nothing) {
	Rig rig;
	rig.flow->ask_cancel_all(3);
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().heading, "Cancel all installs?");
	CHECK(rig.flow->prompt().body.find("3 installs are running or waiting") != std::string::npos);
	CHECK(rig.flow->prompt().body.find("Nothing is deleted") != std::string::npos);
	CHECK_EQ(rig.flow->prompt().yes, "Cancel all");
	CHECK_EQ(rig.flow->prompt().no, "Keep installing");
	CHECK(rig.flow->prompt().no_first);   // the focus starts on the safe answer
	CHECK(rig.flow->prompt().about_all);   // the screen names no single install under it
	CHECK_EQ(rig.count("installs/cancel"), 0u);   // asking sends nothing
	rig.flow->answer(false);
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/cancel"), 0u);
	// yes: one request without a path, which is everything
	rig.flow->ask_cancel_all(2);
	rig.flow->answer(true);
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/cancel"), 1u);
	CHECK_EQ(rig.form_of("installs/cancel"), "");
	CHECK(rig.flow->take_accepted());
}

TEST(taking_an_item_off_the_list_asks_first_and_says_the_files_stay) {
	Rig rig;
	const Installs in = ready();
	const Item *it = find(in, "Ember.Frontier.pkg");
	CHECK(it != nullptr);
	rig.flow->ask_dismiss(*it);
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().heading, "Take it off this list?");
	CHECK(rig.flow->prompt().body.find("files stay on the console and are not deleted") != std::string::npos);
	CHECK(rig.flow->prompt().no_first);
	CHECK_EQ(rig.count("installs/dismiss"), 0u);
	// no: nothing is sent
	rig.flow->answer(false);
	rig.settle();
	CHECK_EQ(rig.count("installs/dismiss"), 0u);
	CHECK(!rig.flow->take_accepted());
	// yes: the request names the item, the list is read again, a toast says what happened
	rig.flow->ask_dismiss(*it);
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/dismiss"), 1u);
	CHECK_EQ(rig.form_of("installs/dismiss"), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FEmber.Frontier%2FEmber.Frontier.pkg");
	CHECK(rig.flow->take_accepted());
	CHECK(!rig.toasts.empty());
	// it never asks the service to delete anything: the only requests are the dismiss
	for (const Request &r : rig.source->submitted)
		CHECK(r.path == "installs/dismiss");
}

TEST(a_refused_dismissal_comes_back_as_the_services_sentence) {
	Rig rig;
	rig.service->body("installs/dismiss", "{\"ok\":false,\"error\":\"This is being installed. Cancel it first.\"}", 409);
	const Installs in = ready();
	rig.flow->ask_dismiss(*find(in, "Ember.Frontier.pkg"));
	rig.flow->answer(true);
	rig.settle();
	CHECK(!rig.flow->take_accepted());
	CHECK(!rig.toasts.empty());
}

// ---------- cleaning up: remove from the list, delete the downloaded files ----------

namespace {
const char *kEmberPkg = "/data/debrid-manager/downloads/Ember.Frontier/Ember.Frontier.pkg";

std::vector<std::string> tidy_labels(const Item &item, bool enabled_only = true) {
	std::vector<std::string> out;
	for (const Tidy &t : tidy_for(item))
		if (t.enabled || !enabled_only)
			out.push_back(t.label);
	return out;
}
} // namespace

TEST(what_can_be_cleaned_up_depends_on_the_state_of_the_item) {
	using V = std::vector<std::string>;
	const V both{"Remove from list", "Delete downloaded files"};
	const Installs in = ready();
	// ready, failed, installed from here, installed before: the item rests, both are offered
	CHECK(tidy_labels(*find(in, "Lantern.Keeper.pkg")) == both);
	CHECK(tidy_labels(*find(in, "Hollow.Crown.pkg")) == both);        // failed
	CHECK(tidy_labels(*find(in, "Neon.District")) == both);           // installed, files kept
	CHECK(tidy_labels(*find(in, "Ember.Frontier.pkg")) == both);      // the console had it before
	// the files were removed after the install: only the list entry is left to remove
	const Item &gone = *find(in, "Nightfall.Loop.pkg");
	CHECK(gone.removed());
	CHECK(tidy_labels(gone) == (V{"Remove from list"}));
	for (const Tidy &t : tidy_for(gone))
		if (t.kind == TidyKind::DeleteFiles)
			CHECK_EQ(t.reason, std::string("The downloaded files are already gone."));
	// installing, starting or waiting in the queue: neither, and the reason is the service's own sentence
	const Installs run = parse_installs(parse(fixture("installs-progress.json")));
	for (const char *name : {"Lantern.Keeper.pkg", "Lantern.Keeper.Update.pkg", "Copper.Skyline.2.pkg"}) {
		const Item &busy = *find(run, name);
		CHECK(busy.busy());
		CHECK(tidy_labels(busy).empty());
		for (const Tidy &t : tidy_for(busy)) {
			CHECK(!t.enabled);
			CHECK_EQ(t.reason, std::string("This is being installed. Cancel it first."));
		}
		CHECK_EQ(tidy_labels(busy, false).size(), (size_t)2);   // the menus keep their shape: both are always listed
	}
}

namespace {
// What the service answers to "what would deleting these files take" (installs/delete with preview=1): `scope` is its JSON members
std::string preview_body(const std::string &scope, const std::string &token = "9f3a51c0d2b7e481") {
	return "{\"ok\":true,\"preview\":true,\"token\":\"" + token + "\"," + scope + "}";
}
const char *kEmberScope = "\"kind\":\"item\",\"name\":\"Ember.Frontier.pkg\",\"bytes\":56264071577,\"files\":1,\"folders\":0,\"unpacked\":false,\"installed\":true,"
                          "\"paths\":[\"/data/debrid-manager/downloads/Ember.Frontier/Ember.Frontier.pkg\"],\"path_count\":1,\"job_count\":0,\"item_count\":1";
const char *kAccepted = "{\"ok\":true,\"deleting\":true,\"epoch\":42,\"id\":7,\"name\":\"Ember.Frontier.pkg\"}";

// The service as the title meets it: the same route answers the question (preview=1, 200) and then the deletion (with the token, with
// the status the service gives it: 202 when it took it, 409 when it refuses)
void serve_delete(Rig &rig, const std::string &preview, const std::string &deletion, int deletion_status = 200) {
	std::shared_ptr<FixtureService> svc = rig.service;
	rig.source->respond([svc, preview, deletion, deletion_status](const Request &r) {
		if (r.path != "installs/delete")
			return (*svc)(r);
		svc->requests.push_back(r);
		bool asking = false;
		for (const auto &field : r.form)
			if (field.first == "preview")
				asking = true;
		return std::optional<FixedSource::Answer>(FixedSource::Answer{refusal_reply(asking ? 200 : deletion_status, asking ? preview : deletion), 0.0});
	});
}

DeletePreview scope_of(const std::string &scope) { return parse_delete_preview(parse(preview_body(scope))); }
} // namespace

TEST(the_question_names_what_a_deletion_would_take_in_plain_words) {
	// the shared folder of a season: the files, the unpacked game, the size, the downloads that go with it
	DeletePreview many = scope_of("\"kind\":\"job\",\"bytes\":90194313216,\"files\":20,\"folders\":1,\"unpacked\":true,\"installed\":true,\"job_count\":20,\"item_count\":1");
	CHECK(many.valid && many.job && many.unpacked && many.installed);
	CHECK_EQ(many.files, int64_t(20));
	CHECK_EQ(many.jobs, 20);
	CHECK_EQ(delete_question("Lantern Keeper", many, GameState::Installed),
	         std::string("Delete the downloaded files of Lantern Keeper: 20 files and the unpacked game, 84.0 GB, shared by 20 downloads? The installed game stays on your console."));
	// one package: no unpacked game, nobody shares it
	const DeletePreview one = scope_of("\"kind\":\"item\",\"bytes\":13207024435,\"files\":1,\"folders\":0,\"unpacked\":false,\"installed\":false,\"job_count\":1,\"item_count\":1");
	CHECK_EQ(delete_question("Lantern Keeper", one, GameState::NotInstalled),
	         std::string("Delete the downloaded files of Lantern Keeper: 1 file, 12.3 GB? It is not installed, so you would need to download it again."));
	// thousands are grouped; a size the service could not measure is left out; the console's answer is not known
	const DeletePreview big = scope_of("\"kind\":\"item\",\"bytes\":0,\"files\":4213,\"unpacked\":true,\"job_count\":2,\"item_count\":0");
	CHECK_EQ(delete_question("Lantern.Keeper.zip", big, GameState::Unknown),
	         std::string("Delete the downloaded files of Lantern.Keeper.zip: 4,213 files and the unpacked game, shared by 2 downloads? You would need to download it again."));
	// an answer that is not a preview (a refusal, no token) is not one
	CHECK(!parse_delete_preview(parse("{\"ok\":false,\"error\":\"x\",\"code\":\"unchecked\"}")).valid);
	CHECK(!parse_delete_preview(parse("{\"ok\":true,\"preview\":true,\"bytes\":1}")).valid);
	// what the console says of the items inside the scope; the Install list adds to it
	CHECK(scope_game_state(many) == GameState::Installed);
	CHECK(scope_game_state(one) == GameState::NotInstalled);
	CHECK(scope_game_state(big) == GameState::Unknown);
	CHECK(merged(GameState::Unknown, GameState::NotInstalled) == GameState::NotInstalled);
	CHECK(merged(GameState::NotInstalled, GameState::Installed) == GameState::Installed);
	CHECK(merged(GameState::Unknown, GameState::Unknown) == GameState::Unknown);
	CHECK_EQ(freed_text(13207024435), std::string("Freed 12.3 GB"));
	// what the console says of a download that lists several things: installed when any of them is
	const Installs in = ready();
	CHECK(game_state_of(std::vector<const Item *>{}) == GameState::Unknown);
	CHECK(game_state_of({find(in, "Lantern.Keeper.pkg")}) == GameState::NotInstalled);
	CHECK(game_state_of({find(in, "Lantern.Keeper.pkg"), find(in, "Neon.District")}) == GameState::Installed);
	CHECK(game_state_of({find(in, "Ember.Frontier.pkg")}) == GameState::Installed);
}

TEST(deleting_the_files_of_an_installed_item_asks_the_service_then_the_user_and_sends_the_token) {
	Rig rig;
	serve_delete(rig, preview_body(kEmberScope), kAccepted, 202);
	const Installs in = ready();
	const Item &it = *find(in, "Ember.Frontier.pkg");   // the console has it
	CHECK(rig.flow->ask_delete_files(it));
	// first the service is asked what it would take: nothing is deleted, nothing is asked of the user yet
	CHECK_EQ(rig.count("installs/delete"), 1u);
	CHECK_EQ(rig.form_of("installs/delete"), std::string("path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FEmber.Frontier%2FEmber.Frontier.pkg&preview=1"));
	CHECK(!rig.flow->prompt().open);
	rig.settle();
	const Prompt &p = rig.flow->prompt();
	CHECK(p.open);
	CHECK_EQ(p.heading, std::string("Delete downloaded files?"));
	CHECK_EQ(p.body, std::string("Delete the downloaded files of Ember Frontier: 1 file, 52.4 GB? The installed game stays on your console."));
	CHECK_EQ(p.yes, std::string("Delete"));
	CHECK_EQ(p.no, std::string("Keep"));
	CHECK(p.danger);       // the screen draws Delete as the destructive choice
	CHECK(p.no_first);     // and the focus starts on Keep
	CHECK(p.about_all);    // the body names the item: the screen does not name it twice
	CHECK_EQ(rig.count("installs/delete"), 1u);   // still only the question
	// Keep: nothing more is sent, nothing changes
	rig.flow->answer(false);
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/delete"), 1u);
	CHECK(!rig.flow->take_accepted());
	CHECK(rig.flow->take_deletes().empty());
	CHECK(rig.toasts.empty());
	// Delete: one request that names the item and carries the token of that question; the service takes it and answers at once
	CHECK(rig.flow->ask_delete_files(it));
	rig.settle();
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/delete"), 3u);
	CHECK_EQ(rig.form_of("installs/delete", 2), std::string("path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FEmber.Frontier%2FEmber.Frontier.pkg&token=9f3a51c0d2b7e481"));
	CHECK(rig.flow->take_accepted());              // the list is read again: the item says "Deleting..."
	const std::vector<int64_t> taken = rig.flow->take_deletes();
	CHECK_EQ(taken.size(), (size_t)1);
	CHECK_EQ(taken[0], delete_key(42, 7));          // the run of the service and the id: what the result is followed by
	CHECK(rig.toasts.empty());                      // the answer is not a result: no "Freed" yet
	// nothing but that route was used: it never uninstalls, never asks for anything else
	for (const Request &r : rig.source->submitted)
		CHECK(r.path == "installs/delete");
}

TEST(the_question_of_a_download_that_shares_its_folder_says_so) {
	Rig rig;
	serve_delete(rig, preview_body("\"kind\":\"item\",\"bytes\":90194313216,\"files\":20,\"folders\":1,\"unpacked\":true,\"installed\":false,\"job_count\":20,\"item_count\":1"), kAccepted, 202);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Lantern.Keeper.pkg")));
	rig.settle();
	CHECK_EQ(rig.flow->prompt().body,
	         std::string("Delete the downloaded files of Lantern Keeper: 20 files and the unpacked game, 84.0 GB, shared by 20 downloads? "
	                     "It is not installed, so you would need to download it again."));
	CHECK(rig.flow->prompt().danger && rig.flow->prompt().no_first);
	rig.flow->answer(false);
	CHECK_EQ(rig.count("installs/delete"), 1u);
}

TEST(a_refusal_to_say_what_a_delete_would_take_is_a_toast_and_no_question) {
	Rig rig;
	// (the service answers a refusal to the question itself)
	rig.service->body("installs/delete", "{\"ok\":false,\"error\":\"The console runs this game from these files, so they stay.\",\"code\":\"in_place\"}", 409);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Lantern.Keeper.pkg")));
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/delete"), 1u);   // asked once, and nothing was sent to delete
	CHECK(!rig.flow->take_accepted());
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("The console runs this game from these files, so they stay."));
	CHECK(rig.toasts.items()[0].kind == ToastKind::Error);
	// doubt is said in the service's own words too (it may not know whether the console runs a game from there)
	Rig doubt;
	doubt.service->body("installs/delete",
	                    "{\"ok\":false,\"error\":\"Debrid Manager can't check that the console doesn't run a game from these files, so they stay. Try again once ShadowMountPlus is running.\",\"code\":\"unchecked\"}", 409);
	CHECK(doubt.flow->ask_delete_files(*find(in, "Lantern.Keeper.pkg")));
	doubt.settle();
	CHECK(!doubt.flow->prompt().open);
	CHECK_EQ(doubt.toasts.items().size(), (size_t)1);
	CHECK_EQ(doubt.toasts.items()[0].text,
	         std::string("Debrid Manager can't check that the console doesn't run a game from these files, so they stay. Try again once ShadowMountPlus is running."));
	// the service not answering at all is said in plain words too
	Rig down;
	down.source->respond([](const Request &) {
		Reply nothing;
		nothing.unreachable = true;
		return std::optional<FixedSource::Answer>(FixedSource::Answer{nothing, 0.0});
	});
	CHECK(down.flow->ask_delete_files(*find(in, "Lantern.Keeper.pkg")));
	down.settle();
	CHECK(!down.flow->prompt().open);
	CHECK_EQ(down.toasts.items().size(), (size_t)1);
	CHECK_EQ(down.toasts.items()[0].text, std::string("The Debrid Manager service did not answer."));
}

TEST(a_delete_the_service_refuses_after_the_question_is_a_toast_and_the_item_stays) {
	// the files changed between the question and the answer (409 changed), or something started working on them
	Rig rig;
	serve_delete(rig, preview_body(kEmberScope),
	             "{\"ok\":false,\"error\":\"What would be deleted has changed since you were asked. Ask again.\",\"code\":\"changed\"}", 409);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	rig.settle();
	CHECK(rig.flow->prompt().open);
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/delete"), 2u);
	CHECK(!rig.flow->take_accepted());   // the list is not read as if something had gone
	CHECK(rig.flow->take_deletes().empty());
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("What would be deleted has changed since you were asked. Ask again."));
	CHECK(rig.toasts.items()[0].kind == ToastKind::Error);
	// a token is only used once: a second yes (a double press) sends nothing
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/delete"), 2u);
}

TEST(a_second_question_waits_for_the_first_to_be_measured) {
	Rig rig;
	serve_delete(rig, preview_body(kEmberScope), kAccepted, 202);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	CHECK(!rig.flow->ask_delete_files(*find(in, "Lantern.Keeper.pkg")));   // the service is still measuring the first
	CHECK_EQ(rig.count("installs/delete"), 1u);
	rig.settle();
	CHECK(rig.flow->prompt().open);
}

TEST(while_the_service_measures_a_deletion_no_other_question_opens) {
	Rig rig;
	serve_delete(rig, preview_body(kEmberScope), kAccepted, 202);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	CHECK(rig.flow->preparing());
	// the user goes on pressing: taking an item off the list, clearing the installed ones, Cancel all, installing: none of them asks now
	CHECK(!rig.flow->ask_dismiss(*find(in, "Nightfall.Loop.pkg")));
	CHECK(!rig.flow->ask_clear_installed({kEmberPkg}));
	CHECK(!rig.flow->ask_cancel_all(2));
	rig.flow->add(*find(in, "Lantern.Keeper.pkg"), "");
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/add"), 0u);
	CHECK(!rig.toasts.empty());   // each says why in plain words
	CHECK_EQ(rig.toasts.items().back().text, std::string("Wait a moment: the service is still checking what would be deleted."));
	// the answer comes: its question opens, on the safe choice
	rig.settle();
	CHECK(!rig.flow->preparing());
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().heading, std::string("Delete downloaded files?"));
	CHECK_EQ(rig.flow->focus(), 1);
	// afterwards they ask again, as before
	rig.flow->answer(false);
	CHECK(rig.flow->ask_dismiss(*find(in, "Nightfall.Loop.pkg")));
}

TEST(a_question_that_takes_the_place_of_another_starts_on_the_safe_choice) {
	Rig rig;
	const Installs in = ready();
	CHECK(rig.flow->ask_dismiss(*find(in, "Nightfall.Loop.pkg")));
	CHECK_EQ(rig.flow->focus(), 1);
	rig.flow->focus_to(0);   // the pad is on the yes button
	CHECK_EQ(rig.flow->focus(), 0);
	CHECK(rig.flow->ask_cancel_all(2));   // another question comes in its place
	CHECK_EQ(rig.flow->focus(), 1);
	rig.flow->focus_to(0);
	CHECK(rig.flow->ask_clear_installed({kEmberPkg}));
	CHECK_EQ(rig.flow->focus(), 1);
	// the same for a question the service's refusal asks while another is open
	rig.flow->focus_to(0);
	rig.service->body("installs/add", kConfirmBody, 409);
	rig.flow->add(*find(in, "Ember.Frontier.pkg"), "");
	rig.settle();
	CHECK_EQ(rig.flow->prompt().heading, std::string("Install an older version?"));
	CHECK_EQ(rig.flow->focus(), 1);
	// and the delete question, whatever the pad was on when its answer came
	Rig del;
	serve_delete(del, preview_body(kEmberScope), kAccepted, 202);
	CHECK(del.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	del.flow->focus_to(0);   // (a stale press of the pad)
	del.settle();
	CHECK(del.flow->prompt().open);
	CHECK_EQ(del.flow->focus(), 1);
	// the pad moves it, and only the pad
	del.flow->focus_to(0);
	CHECK_EQ(del.flow->focus(), 0);
}

TEST(a_press_just_after_the_delete_question_appears_keeps_the_files) {
	Rig rig;
	serve_delete(rig, preview_body(kEmberScope), kAccepted, 202);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	rig.settle();
	CHECK(rig.flow->prompt().open);
	// Cross at that moment answers with the button that has the pad: Keep. Nothing is sent, and the question is gone
	CHECK(!rig.flow->press());
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.count("installs/delete"), 1u);   // only the question
	CHECK(rig.flow->take_deletes().empty());
	// a second press, on nothing, sends nothing either
	CHECK(!rig.flow->press());
	rig.settle();
	CHECK_EQ(rig.count("installs/delete"), 1u);
	// only a pad that moved to Delete deletes
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	rig.settle();
	rig.flow->focus_to(0);
	CHECK(rig.flow->press());
	rig.settle();
	CHECK_EQ(rig.count("installs/delete"), 3u);
}

TEST(a_question_that_was_open_before_the_answer_came_is_not_replaced_by_it) {
	// an install whose answer needs a confirmation, and the question of a deletion that was asked just after it: the first answer comes
	// first and opens its question; the deletion's does not open over it (a press meant for the one could answer the other)
	Rig rig;
	rig.service->body("installs/add", kConfirmBody, 409);
	serve_delete(rig, preview_body(kEmberScope), kAccepted, 202);
	const Installs in = ready();
	rig.flow->add(*find(in, "Ember.Frontier.pkg"), "");
	CHECK(rig.flow->ask_delete_files(*find(in, "Lantern.Keeper.pkg")));
	rig.settle();
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().heading, std::string("Install an older version?"));   // the first stays
	CHECK_EQ(rig.flow->focus(), 1);
	CHECK_EQ(rig.toasts.items().back().text, std::string("Ask again to delete these files."));
	CHECK(!rig.flow->preparing());
	// its answer is the install's, never a delete
	rig.flow->focus_to(0);
	rig.flow->press();
	rig.settle();
	CHECK_EQ(rig.count("installs/delete"), 1u);
}

TEST(a_deletion_that_takes_a_while_to_measure_says_so_after_a_moment) {
	Rig rig;
	serve_delete(rig, preview_body(kEmberScope), kAccepted, 202);
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	rig.flow->tick(0.5f);
	CHECK(rig.toasts.empty());   // an answer that comes at once needs no word
	rig.flow->tick(1.2f);
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK(rig.toasts.items()[0].kind == ToastKind::Info);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("Checking what would be deleted. A big folder takes a moment..."));
	rig.flow->tick(5.0f);
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);   // once
	rig.settle();
	rig.flow->answer(false);
	// and a quick one never does
	Rig quick;
	serve_delete(quick, preview_body(kEmberScope), kAccepted, 202);
	CHECK(quick.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	quick.settle();
	quick.flow->tick(10.0f);
	CHECK(quick.toasts.empty());
}

TEST(a_deletion_request_that_got_no_answer_does_not_say_the_service_did_not_answer) {
	// the question is asked and answered; the deletion itself is the request that gets no answer: it may or may not have started
	Rig rig;
	std::shared_ptr<FixtureService> svc = rig.service;
	std::string preview = preview_body(kEmberScope);
	rig.source->respond([svc, preview](const Request &r) {
		if (r.path != "installs/delete")
			return (*svc)(r);
		svc->requests.push_back(r);
		bool asking = false;
		for (const auto &field : r.form)
			if (field.first == "preview")
				asking = true;
		if (asking)
			return std::optional<FixedSource::Answer>(FixedSource::Answer{refusal_reply(200, preview), 0.0});
		Reply nothing;
		nothing.unreachable = true;
		return std::optional<FixedSource::Answer>(FixedSource::Answer{nothing, 0.0});
	});
	const Installs in = ready();
	CHECK(rig.flow->ask_delete_files(*find(in, "Ember.Frontier.pkg")));
	rig.settle();
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("The deletion may not have started. Look at the list before you ask again."));
	CHECK(rig.flow->take_deletes().empty());
}

TEST(an_item_being_installed_or_already_cleaned_up_is_not_asked_about_deleting) {
	Rig rig;
	const Installs run = parse_installs(parse(fixture("installs-progress.json")));
	// installing: no question, the reason is a toast, nothing is sent
	CHECK(!rig.flow->ask_delete_files(*find(run, "Lantern.Keeper.pkg")));
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("This is being installed. Cancel it first."));
	// the same for taking it off the list
	CHECK(!rig.flow->ask_dismiss(*find(run, "Lantern.Keeper.Update.pkg")));
	CHECK(!rig.flow->prompt().open);
	// its files were removed after the install: nothing to delete, said plainly
	const Installs in = ready();
	CHECK(!rig.flow->ask_delete_files(*find(in, "Nightfall.Loop.pkg")));
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.toasts.items().back().text, std::string("The downloaded files are already gone."));
	CHECK(rig.source->submitted.empty());
	// the ordinary removal is still asked for an item that rests
	CHECK(rig.flow->ask_dismiss(*find(in, "Nightfall.Loop.pkg")));
	CHECK(rig.flow->prompt().open);
}

TEST(an_item_whose_files_are_being_deleted_says_so_and_offers_nothing) {
	const Installs in = ready();
	Item it = *find(in, "Lantern.Keeper.pkg");
	CHECK(!it.deleting);
	it.deleting = true;
	const Words w = words_of(it, -1.0);
	CHECK_EQ(w.chip, std::string("Deleting..."));
	CHECK(w.tone == Tone::Busy);
	CHECK(!w.detail.empty());
	const Action a = action_for(it);
	CHECK(a.kind == ActionKind::None);
	CHECK(!a.reason.empty());
	for (const Tidy &t : tidy_for(it)) {
		CHECK(!t.enabled);   // not asked twice, not taken off the list under the deletion
		CHECK_EQ(t.reason, std::string("The downloaded files are being deleted."));
	}
	// ... and an installed one is not cleared from the list while it goes
	Item installed = *find(in, "Ember.Frontier.pkg");
	std::vector<Item> items{installed};
	CHECK_EQ(clearable_installed(items).size(), (size_t)1);
	items[0].deleting = true;
	CHECK(clearable_installed(items).empty());
	// the service's answer says it: "deleting" on an item, and the list of deletions
	json::Value doc = parse("{\"revision\":3,\"items\":[{\"path\":\"/d/a.pkg\",\"name\":\"a.pkg\",\"state\":\"ready\",\"deleting\":true},{\"path\":\"/d/b.pkg\",\"name\":\"b.pkg\",\"state\":\"ready\"}],"
	                       "\"deletes\":[{\"id\":7,\"state\":\"deleting\",\"kind\":\"job\",\"name\":\"a.zip\",\"path\":\"\",\"jobs\":[4,5],\"freed\":0,\"removed_jobs\":0,\"error\":\"\",\"code\":\"\"},"
	                       "{\"id\":6,\"state\":\"failed\",\"kind\":\"item\",\"name\":\"c.pkg\",\"path\":\"/d/c.pkg\",\"jobs\":[],\"freed\":0,\"removed_jobs\":0,\"error\":\"Another install still needs these files.\",\"code\":\"busy\"}]}");
	const Installs parsed = parse_installs(doc);
	CHECK(parsed.items[0].deleting && !parsed.items[1].deleting);
	CHECK_EQ(parsed.deletes.size(), (size_t)2);
	CHECK_EQ(parsed.deletes[0].id, 7);
	CHECK_EQ(parsed.deletes[0].state, std::string("deleting"));
	CHECK_EQ(parsed.deletes[0].jobs.size(), (size_t)2);
	CHECK_EQ(parsed.deletes[1].error, std::string("Another install still needs these files."));
}

TEST(an_item_a_deletion_only_partly_took_cannot_be_installed_but_can_be_deleted_again) {
	const Installs in = parse_installs(parse("{\"revision\":1,\"items\":[{\"path\":\"/d/g\",\"name\":\"g\",\"source_type\":\"folder\",\"state\":\"failed\","
	                                         "\"error\":\"Some of its files could not be deleted, so it is not complete any more. Delete the downloaded files again to remove the rest.\","
	                                         "\"can_install\":false,\"partial\":true}]}"));
	const Item &it = in.items[0];
	CHECK(it.partial);
	const Action a = action_for(it);
	CHECK(!a.enabled);
	CHECK_EQ(a.reason, std::string("Some of its files were deleted, so it is not complete. Delete the downloaded files, then download it again."));
	// deleting what is left is still offered
	for (const Tidy &t : tidy_for(it))
		CHECK(t.enabled);
}

namespace {
Snapshot installs_answer(const std::string &deletes, uint32_t answers, int64_t at_ms) {
	Snapshot s;
	s.installs.value = parse("{\"revision\":" + std::to_string(answers) + ",\"items\":[],\"deletes\":" + deletes + "}");
	s.installs.at_ms = at_ms;
	s.installs_answers = answers;
	return s;
}
std::string delete_entry(int id, const std::string &state, int64_t freed = 0, const std::string &error = "", const std::string &jobs = "[]", int epoch = 0) {
	return "{\"epoch\":" + std::to_string(epoch) + ",\"id\":" + std::to_string(id) + ",\"state\":\"" + state + "\",\"kind\":\"item\",\"name\":\"x\",\"path\":\"/d/x.pkg\",\"jobs\":" + jobs + ",\"freed\":" + std::to_string(freed) +
	       ",\"removed_jobs\":0,\"error\":\"" + error + "\",\"code\":\"\"}";
}
} // namespace

TEST(a_deletion_is_followed_in_the_list_until_it_says_how_it_went) {
	InstallsMonitor m;
	CHECK(!m.deletes_waiting());
	m.expect_delete(7);
	CHECK(m.deletes_waiting());   // the title keeps asking for the list
	// running: the download is "being deleted", no result yet
	CHECK(m.observe(installs_answer("[" + delete_entry(7, "deleting", 0, "", "[22]") + "]", 1, 1000)));
	CHECK(m.job_deleting(22));
	CHECK(!m.job_deleting(23));
	CHECK(m.deletes_waiting());
	CHECK(m.take_delete_notes().empty());
	// done: one note, "Freed 12.3 GB", once, and the title stops asking
	CHECK(m.observe(installs_answer("[" + delete_entry(7, "done", 13207024435) + "]", 2, 2000)));
	CHECK(!m.job_deleting(22));
	CHECK(!m.deletes_waiting());
	std::vector<InstallsMonitor::DeleteNote> notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("Freed 12.3 GB"));
	CHECK(notes[0].ok);
	CHECK(m.take_delete_notes().empty());
	// the result stays in the service's list for a while: the same answer again says nothing more
	CHECK(m.observe(installs_answer("[" + delete_entry(7, "done", 13207024435) + "]", 3, 3000)));
	CHECK(m.take_delete_notes().empty());
	// failed: the service's reason
	m.expect_delete(8);
	CHECK(m.observe(installs_answer("[" + delete_entry(8, "failed", 0, "Another install still needs these files.") + "]", 4, 4000)));
	notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("Another install still needs these files."));
	CHECK(!notes[0].ok);
	CHECK(!m.deletes_waiting());
	// a failure with no reason still says something in plain words
	m.expect_delete(9);
	CHECK(m.observe(installs_answer("[" + delete_entry(9, "failed") + "]", 5, 5000)));
	notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("The downloaded files could not be deleted."));
	// two at once are told in order, each once
	m.expect_delete(10);
	m.expect_delete(11);
	CHECK(m.observe(installs_answer("[" + delete_entry(10, "done", 1048576) + "," + delete_entry(11, "deleting") + "]", 6, 6000)));
	CHECK_EQ(m.take_delete_notes().size(), (size_t)1);
	CHECK(m.deletes_waiting());
	CHECK(m.observe(installs_answer("[" + delete_entry(10, "done", 1048576) + "," + delete_entry(11, "done", 2097152) + "]", 7, 7000)));
	notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("Freed 2.0 MB"));
	CHECK(!m.deletes_waiting());
	// a service that restarted forgets its deletions: the title stops following it after a few answers without it (the list may be older
	// than the request) and says that it did not finish, with what to do
	m.expect_delete(12);
	for (uint32_t i = 0; i < 6; i++) {
		CHECK(m.deletes_waiting());
		CHECK(m.take_delete_notes().empty());   // not before the last
		CHECK(m.observe(installs_answer("[]", 8 + i, 8000 + i * 1000)));
	}
	CHECK(!m.deletes_waiting());
	notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK(!notes[0].ok);
	CHECK_EQ(notes[0].text, std::string("The deletion did not finish. Some of the downloaded files may be left: look at the list and delete them again."));
	CHECK(m.take_delete_notes().empty());
	// a deletion the service says did not finish before it stopped (its list has it from its start) is told once, though this title never
	// asked for it: the title may have been closed with it
	const std::string cut = "{\"id\":3,\"state\":\"failed\",\"kind\":\"item\",\"name\":\"Ember.Frontier.pkg\",\"path\":\"\",\"jobs\":[],\"freed\":0,\"removed_jobs\":0,"
	                        "\"error\":\"The deletion of Ember.Frontier.pkg did not finish, so part of its files may be left. Delete the downloaded files again to remove the rest.\",\"code\":\"interrupted\"}";
	InstallsMonitor fresh;
	CHECK(fresh.observe(installs_answer("[" + cut + "]", 1, 1000)));
	notes = fresh.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK(!notes[0].ok);
	CHECK_EQ(notes[0].text, std::string("The deletion of Ember.Frontier.pkg did not finish, so part of its files may be left. Delete the downloaded files again to remove the rest."));
	CHECK(fresh.observe(installs_answer("[" + cut + "]", 2, 2000)));
	CHECK(fresh.take_delete_notes().empty());   // once
	CHECK(!fresh.deletes_waiting());           // nothing to keep polling for
}

namespace {
std::string interrupted_entry(int id, int epoch, const std::string &name) {
	return "{\"epoch\":" + std::to_string(epoch) + ",\"id\":" + std::to_string(id) + ",\"state\":\"failed\",\"kind\":\"item\",\"name\":\"" + name +
	       "\",\"path\":\"\",\"jobs\":[],\"freed\":0,\"removed_jobs\":0,\"error\":\"The deletion of " + name + " did not finish, so part of its files may be left.\",\"code\":\"interrupted\"}";
}
} // namespace

TEST(the_ids_of_a_restarted_service_are_not_the_ids_of_the_one_before) {
	// The ids of the deletions start at 1 with each run of the service, so a deletion is known by its run and its id together.
	InstallsMonitor m;
	// this title followed the deletion 1 of the run 5; the service restarted, and lists the one it lost, as the interrupted deletion 1 of
	// the run 9: the same event, told once (by the service's own words), not a second time for what was followed
	m.expect_delete(delete_key(5, 1));
	CHECK(m.observe(installs_answer("[" + interrupted_entry(1, 9, "Ember.Frontier.pkg") + "]", 1, 1000)));
	std::vector<InstallsMonitor::DeleteNote> notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("The deletion of Ember.Frontier.pkg did not finish, so part of its files may be left."));
	CHECK(!m.deletes_waiting());
	for (uint32_t i = 0; i < 8; i++)
		CHECK(m.observe(installs_answer("[" + interrupted_entry(1, 9, "Ember.Frontier.pkg") + "]", 2 + i, 2000 + i * 1000)));
	CHECK(m.take_delete_notes().empty());
	// a deletion of this run that has the same id as that entry, followed now, is its own: it says how it went, once
	m.expect_delete(delete_key(9, 2));
	CHECK(m.observe(installs_answer("[" + interrupted_entry(1, 9, "Ember.Frontier.pkg") + "," + delete_entry(2, "done", 1048576, "", "[]", 9) + "]", 20, 20000)));
	notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("Freed 1.0 MB"));
	// the service stops in the middle of another one, in a later run: its entry has the id 1 again, and it is told too
	CHECK(m.observe(installs_answer("[" + interrupted_entry(1, 11, "Lantern.Keeper.pkg") + "]", 21, 21000)));
	notes = m.take_delete_notes();
	CHECK_EQ(notes.size(), (size_t)1);
	CHECK_EQ(notes[0].text, std::string("The deletion of Lantern.Keeper.pkg did not finish, so part of its files may be left."));
	CHECK(m.observe(installs_answer("[" + interrupted_entry(1, 11, "Lantern.Keeper.pkg") + "]", 22, 22000)));
	CHECK(m.take_delete_notes().empty());
	// a deletion that the service accepted without saying which run it is (an older service) is followed by its id alone
	InstallsMonitor old;
	old.expect_delete(delete_key(0, 3));
	CHECK(old.observe(installs_answer("[" + delete_entry(3, "done", 2097152) + "]", 1, 1000)));
	CHECK_EQ(old.take_delete_notes().size(), (size_t)1);
}

TEST(clear_installed_takes_every_installed_item_off_the_list_and_deletes_nothing) {
	Rig rig;
	const Installs in = ready();
	// the header's "installed": installed from here, installed before, and cleaned up after the install; a failure and the ready ones stay
	const std::vector<std::string> paths = clearable_installed(in.items);
	CHECK_EQ(paths.size(), (size_t)3);
	CHECK(std::find(paths.begin(), paths.end(), std::string(kEmberPkg)) != paths.end());
	CHECK(std::find(paths.begin(), paths.end(), std::string("/data/debrid-manager/downloads/Neon.District.PS5/Neon.District")) != paths.end());
	CHECK(std::find(paths.begin(), paths.end(), std::string("/data/debrid-manager/downloads/Lantern.Keeper/Lantern.Keeper.pkg")) == paths.end());
	CHECK_EQ(static_cast<int>(paths.size()), counts_of(in.items).installed);
	// a question first, about the list, with the safe answer under the focus
	CHECK(rig.flow->ask_clear_installed(paths));
	const Prompt &p = rig.flow->prompt();
	CHECK(p.open && p.no_first && p.about_all && !p.danger);
	CHECK_EQ(p.heading, std::string("Clear installed from the list?"));
	CHECK_EQ(p.body, std::string("3 installed items leave this list. Nothing is deleted: the downloaded files stay on the console."));
	CHECK_EQ(p.yes, std::string("Clear"));
	CHECK_EQ(p.no, std::string("Keep them"));
	rig.flow->answer(false);
	rig.settle();
	CHECK(rig.source->submitted.empty());
	// yes: one dismissal for each (the service's list-only route), never a delete
	CHECK(rig.flow->ask_clear_installed(paths));
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/dismiss"), 3u);
	CHECK_EQ(rig.count("installs/delete"), 0u);
	CHECK_EQ(rig.source->submitted.size(), (size_t)3);
	CHECK(rig.flow->take_accepted());
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("3 installed items left the list. The files are still on the console."));
	// one installed item is said in the singular
	Rig one;
	CHECK(one.flow->ask_clear_installed({kEmberPkg}));
	CHECK_EQ(one.flow->prompt().body, std::string("One installed item leaves this list. Nothing is deleted: the downloaded files stay on the console."));
	one.flow->answer(true);
	one.settle();
	CHECK_EQ(one.toasts.items()[0].text, std::string("One installed item left the list. The files are still on the console."));
}

TEST(clear_installed_takes_the_stream_installs_too) {
	Rig rig;
	rig.service->body("stream/clear", "{\"ok\":true}");
	CHECK(rig.flow->ask_clear_installed({kEmberPkg}, 2));
	CHECK_EQ(rig.flow->prompt().body, "3 installed items leave this list. Nothing is deleted: the downloaded files stay on the console.");
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/dismiss"), 1u);
	CHECK_EQ(rig.count("stream/clear"), 1u);
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, "3 installed items left the list. The files are still on the console.");
	// they have no files: the words are about the games
	Rig only;
	only.service->body("stream/clear", "{\"ok\":true}");
	CHECK(only.flow->ask_clear_installed({}, 1));
	CHECK_EQ(only.flow->prompt().body, "One installed item leaves this list. The game stays installed.");
	only.flow->answer(true);
	only.settle();
	CHECK_EQ(only.count("stream/clear"), 1u);
	CHECK_EQ(only.toasts.items()[0].text, "One installed item left the list. The game is still installed.");
}

TEST(clear_installed_with_nothing_installed_says_so_and_asks_nothing) {
	Rig rig;
	const Installs run = parse_installs(parse(fixture("installs-progress.json")));
	std::vector<Item> resting;
	for (const Item &it : run.items)
		if (!installed_on_console(it))
			resting.push_back(it);
	CHECK(clearable_installed(resting).empty());
	CHECK(!rig.flow->ask_clear_installed(clearable_installed(resting)));
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("Nothing on the list is installed."));
	CHECK(rig.source->submitted.empty());
	// an installed item that is being installed again is being worked on: it is not cleared
	Item again = *find(ready(), "Neon.District");
	again.state = State::Installing;
	CHECK(clearable_installed({again}).empty());
}

TEST(a_refusal_while_clearing_is_a_toast_and_the_others_still_leave_the_list) {
	Rig rig;
	rig.service->body("installs/dismiss", "{\"ok\":false,\"error\":\"This is being installed. Cancel it first.\"}", 409);
	CHECK(rig.flow->ask_clear_installed({kEmberPkg, "/data/debrid-manager/downloads/Lantern.Keeper/Lantern.Keeper.pkg"}));
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.count("installs/dismiss"), 2u);
	CHECK(!rig.flow->take_accepted());   // nothing left the list
	CHECK_EQ(rig.toasts.items().size(), (size_t)1);
	CHECK_EQ(rig.toasts.items()[0].text, std::string("This is being installed. Cancel it first."));
}

TEST(the_confirmation_of_an_older_version_starts_on_the_safe_choice) {
	Rig rig;
	rig.service->body("installs/add", kConfirmBody, 409);
	const Installs in = ready();
	rig.flow->add(*find(in, "Ember.Frontier.pkg"), "");
	rig.settle();
	CHECK(rig.flow->prompt().no_first);
}

TEST(already_installed_asks_in_its_own_words) {
	Rig rig;
	rig.service->body("installs/add", "{\"ok\":false,\"error\":\"Already installed.\",\"code\":\"already_installed\",\"needs_confirmation\":true,\"offer_base_first\":false,\"base_path\":\"\"}", 409);
	const Installs in = ready();
	rig.flow->add(*find(in, "Ember.Frontier.pkg"), "");
	rig.settle();
	CHECK_EQ(rig.flow->prompt().heading, "Install it again?");
	CHECK_EQ(rig.flow->prompt().body, "Already installed.");
}

TEST(a_patch_without_its_base_offers_the_base_first) {
	Rig rig;
	rig.service->body("installs/add", kBaseBody, 409);
	const Installs in = ready();
	rig.flow->add(*find(in, "Lantern.Keeper.Frost.Pack.pkg"), "");
	rig.settle();
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().heading, "The base game is not installed.");
	CHECK_EQ(rig.flow->prompt().yes, "Install the base game first");
	CHECK(rig.toasts.empty());
	rig.service = std::make_shared<FixtureService>(fixture_dir());
	auto svc = rig.service;
	rig.source->respond([svc](const Request &r) { return (*svc)(r); });
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.form_of("installs/add", 1), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FLantern.Keeper%2FLantern.Keeper.Frost.Pack.pkg&base_first=1");
	CHECK(rig.flow->take_accepted());
}

TEST(a_confirmation_then_the_base_keeps_both_flags) {
	// older version AND missing base: after the confirmation the next refusal offers the base, and the answer sends both
	Rig rig;
	rig.service->body("installs/add", kConfirmBody, 409);
	const Installs in = ready();
	rig.flow->add(*find(in, "Lantern.Keeper.Update.pkg"), "");
	rig.settle();
	rig.service = std::make_shared<FixtureService>(fixture_dir());
	rig.service->body("installs/add", kBaseBody, 409);
	auto svc = rig.service;
	rig.source->respond([svc](const Request &r) { return (*svc)(r); });
	rig.flow->answer(true);
	rig.settle();
	CHECK(rig.flow->prompt().open);
	CHECK_EQ(rig.flow->prompt().yes, "Install the base game first");
	rig.service = std::make_shared<FixtureService>(fixture_dir());
	auto svc2 = rig.service;
	rig.source->respond([svc2](const Request &r) { return (*svc2)(r); });
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.form_of("installs/add", 2), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FLantern.Keeper%2FLantern.Keeper.Update.pkg&confirm=1&base_first=1");
}

TEST(any_other_refusal_is_a_toast_in_the_services_sentence) {
	Rig rig;
	rig.service->body("installs/add",
	                  "{\"ok\":false,\"error\":\"There is not enough room on USB drive 1 to install this. It needs about 3.0 GB and 2.1 GB is free.\",\"code\":\"space\","
	                  "\"needs_confirmation\":false,\"offer_base_first\":false}",
	                  507);
	const Installs in = ready();
	rig.flow->add(*find(in, "Tidal.Vault"), "/mnt/usb0/homebrew");
	rig.settle();
	CHECK(!rig.flow->prompt().open);
	CHECK_EQ(rig.toasts.items().size(), 1u);
	if (!rig.toasts.items().empty()) {
		CHECK_EQ(rig.toasts.items()[0].text, "There is not enough room on USB drive 1 to install this. It needs about 3.0 GB and 2.1 GB is free.");
		CHECK(rig.toasts.items()[0].kind == ToastKind::Error);
	}
	CHECK(!rig.flow->take_accepted());
	// the removed item: the daemon's 409 says so
	rig.service = std::make_shared<FixtureService>(fixture_dir());
	rig.service->body("installs/add", "{\"ok\":false,\"error\":\"This was installed and its files were removed.\",\"code\":\"removed\"}", 409);
	auto svc = rig.service;
	rig.source->respond([svc](const Request &r) { return (*svc)(r); });
	rig.flow->add(*find(in, "Nightfall.Loop.pkg"), "");
	rig.settle();
	CHECK_EQ(rig.toasts.items().back().text, "This was installed and its files were removed.");
}

// Stop and the questions of a stream install, asked by the same dialog as everything else on the Install screen
TEST(stopping_a_stream_install_asks_first) {
	const dl::Item it = dl::install_item(parse("{\"id\":\"51000000\",\"kind\":\"rd\",\"name\":\"Paper.pkg\",\"install\":\"installing\"}"));
	const std::vector<dl::Action> actions = dl::actions_for(it, false);
	Rig rig;
	CHECK(rig.flow->run_stream(it, actions[0]));
	const Prompt &p = rig.flow->prompt();
	CHECK(p.open && p.no_first && p.danger && p.subject == "Paper");
	CHECK_EQ(p.heading, "Stop this install?");
	CHECK_EQ(rig.flow->focus(), 1);
	rig.flow->answer(false);
	rig.settle();
	CHECK(rig.source->submitted.empty());
	CHECK(rig.flow->run_stream(it, actions[0]));
	rig.flow->answer(true);
	rig.settle();
	CHECK_EQ(rig.form_of("stream/remove", 0), "id=51000000&force=1");
	CHECK(rig.flow->take_accepted());
}

TEST(both_buttons_answer_a_stream_installs_question_and_circle_leaves_it_open) {
	const dl::Item it = dl::install_item(parse("{\"id\":\"51000002\",\"kind\":\"rd\",\"name\":\"Paper.pkg\",\"install\":\"needs_answer\",\"questions\":[{\"code\":\"older\",\"text\":\"It is older.\"}]}"));
	const dl::Action ask = dl::actions_for(it, false)[0];
	Rig rig;
	CHECK(rig.flow->run_stream(it, ask));
	CHECK(rig.flow->prompt().open && !rig.flow->prompt().danger);
	CHECK_EQ(rig.flow->prompt().body, "It is older.");
	rig.flow->close();
	CHECK(!rig.flow->prompt().open);
	rig.settle();
	CHECK(rig.source->submitted.empty());
	CHECK(rig.flow->run_stream(it, ask));
	rig.flow->answer(true);
	CHECK(rig.flow->run_stream(it, ask));
	rig.flow->answer(false);
	rig.settle();
	CHECK_EQ(rig.form_of("install/answer", 0), "id=51000002&go=1");
	CHECK_EQ(rig.form_of("install/answer", 1), "id=51000002&go=0");
}

TEST(taking_a_stream_install_off_the_list_needs_no_question) {
	const dl::Item it = dl::install_item(parse("{\"id\":\"51000007\",\"kind\":\"rd\",\"name\":\"Paper.pkg\",\"install\":\"failed\"}"));
	Rig rig;
	CHECK(!rig.flow->run_stream(it, dl::actions_for(it, false)[0]));   // no question opened
	CHECK(!rig.flow->prompt().open);
	rig.settle();
	CHECK_EQ(rig.form_of("stream/remove", 0), "id=51000007");
	// what the service refuses is a toast in its own words
	rig.service->body("stream/remove", "{\"ok\":false,\"error\":\"it is still running: use Stop\"}", 409);
	rig.flow->run_stream(it, dl::actions_for(it, false)[0]);
	rig.settle();
	CHECK_EQ(rig.toasts.items().back().text, "it is still running: use Stop");
}

TEST(cancel_and_rescan_requests) {
	Rig rig;
	const Installs in = parse_installs(parse(fixture("installs-progress.json")));
	rig.flow->cancel(in.items[0]);
	rig.flow->cancel_all();
	rig.flow->rescan();
	rig.settle();
	CHECK_EQ(rig.form_of("installs/cancel", 0), "path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FLantern.Keeper%2FLantern.Keeper.pkg");
	CHECK_EQ(rig.form_of("installs/cancel", 1), "");
	CHECK_EQ(rig.count("installs/rescan"), 1u);
	CHECK(rig.flow->take_accepted());
	// a cancel the service refuses is a toast
	rig.service->body("installs/cancel", "{\"ok\":false,\"error\":\"That is not something being installed.\"}", 404);
	rig.flow->cancel(in.items[1]);
	rig.settle();
	CHECK_EQ(rig.toasts.items().back().text, "That is not something being installed.");
}

TEST(install_requests_are_what_the_service_takes) {
	Request r = api::installs();
	CHECK(!r.post);
	CHECK_EQ(r.path, "installs");
	r = api::installs_rescan();
	CHECK(r.post);
	CHECK_EQ(r.path, "installs/rescan");
	r = api::installs_destinations();
	CHECK_EQ(r.path, "installs/destinations");
	r = api::installs_icon("/data/a b/x.pkg");
	CHECK(r.binary);
	CHECK(!r.post);
	CHECK_EQ(r.path, "installs/icon?path=%2Fdata%2Fa%20b%2Fx.pkg");
	r = api::installs_art("/data/g", "pic1");
	CHECK(r.binary);
	CHECK_EQ(r.path, "installs/art?path=%2Fdata%2Fg&kind=pic1");
	r = api::installs_add("/p", "/d", true, true);
	CHECK(r.post);
	CHECK_EQ(encode_form(r.form), "path=%2Fp&destination=%2Fd&confirm=1&base_first=1");
	CHECK_EQ(encode_form(api::installs_add("/p", "", false, false).form), "path=%2Fp");
	r = api::installs_dismiss("/data/a b/x.pkg");
	CHECK(r.post);
	CHECK_EQ(r.path, "installs/dismiss");
	CHECK_EQ(encode_form(r.form), "path=%2Fdata%2Fa+b%2Fx.pkg");
	// deleting the files: one route for an item and for a whole download, in two steps (what it would take, then the deletion with the
	// token of that), both answered at once: the service deletes in the background
	r = api::installs_delete_preview("/data/a b/x.pkg");
	CHECK(r.post);
	CHECK_EQ(r.path, "installs/delete");
	CHECK_EQ(encode_form(r.form), "path=%2Fdata%2Fa+b%2Fx.pkg&preview=1");
	CHECK_EQ(r.total_ms, kPreviewTotalMs);   // it walks the whole folder: a time of its own
	CHECK(kPreviewTotalMs > kLongTotalMs);
	r = api::installs_delete("/data/a b/x.pkg", "9f3a51c0d2b7e481");
	CHECK(r.post);
	CHECK_EQ(r.path, "installs/delete");
	CHECK_EQ(encode_form(r.form), "path=%2Fdata%2Fa+b%2Fx.pkg&token=9f3a51c0d2b7e481");
	CHECK_EQ(r.total_ms, kLongTotalMs);
	r = api::installs_delete_job_preview(41);
	CHECK(r.post);
	CHECK_EQ(r.path, "installs/delete");
	CHECK_EQ(encode_form(r.form), "job=41&preview=1");
	r = api::installs_delete_job(41, "0a1b2c3d4e5f6071");
	CHECK(r.post);
	CHECK_EQ(r.path, "installs/delete");
	CHECK_EQ(encode_form(r.form), "job=41&token=0a1b2c3d4e5f6071");
	CHECK_EQ(r.total_ms, kLongTotalMs);
}

TEST(a_file_answer_is_bytes_a_404_is_a_sentence) {
	HttpResponse r;
	r.status = 200;
	r.body = "\x89PNG";
	r.connected = true;
	Reply ok = interpret_file(r);
	CHECK(ok.ok);
	CHECK_EQ(ok.body, "\x89PNG");
	r.status = 404;
	Reply none = interpret_file(r);
	CHECK(!none.ok);
	CHECK_EQ(none.status, 404);
	CHECK(!none.error.empty());
	r.status = 200;
	r.body.clear();
	CHECK(!interpret_file(r).ok);   // an empty picture is none
	HttpResponse down;
	down.error = "did not answer";
	CHECK(interpret_file(down).unreachable);
}

// ---------- the pictures ----------

namespace {

struct FakeHost : TextureHost {
	std::uint32_t next = 100;
	std::vector<std::uint32_t> created, destroyed;
	std::vector<std::pair<int, int>> sizes;
	std::uint32_t create(int w, int h, const std::uint8_t *rgba) override {
		(void)rgba;
		created.push_back(next);
		sizes.emplace_back(w, h);
		return next++;
	}
	void destroy(std::uint32_t t) override { destroyed.push_back(t); }
};

struct PictureRig {
	std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(fixture_dir());
	std::shared_ptr<FixedSource> source;
	std::unique_ptr<ResultRouter> router;
	FakeHost host;
	std::unique_ptr<ImageCache> cache;

	PictureRig() {
		Snapshot s;
		s.daemon.state = DaemonState::Connected;
		source = std::make_shared<FixedSource>(s);
		auto svc = service;
		source->respond([svc](const Request &r) { return (*svc)(r); });
		router = std::make_unique<ResultRouter>(*source);
		cache = std::make_unique<ImageCache>(*router, &host);
	}
	void frame() {
		source->tick(0.05);
		router->pump();
		cache->update(0.05f);
	}
	// frames until `done` holds, with the decoding thread given real time
	template <class F> bool wait(F done) {
		for (int i = 0; i < 400; i++) {
			frame();
			if (done())
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}
};

const char *kTidal = "/data/debrid-manager/downloads/Tidal.Vault.Rift.Keeper/Tidal.Vault";
const char *kLanternPkg = "/data/debrid-manager/downloads/Lantern.Keeper/Lantern.Keeper.pkg";

} // namespace

TEST(downscaling_keeps_small_pictures_and_averages_big_ones) {
	Image small;
	small.width = 4;
	small.height = 2;
	small.rgba.assign(32, 200);
	const Image kept = downscale_box(small, 256, 256);
	CHECK_EQ(kept.width, 4);
	CHECK_EQ(kept.rgba.size(), 32u);

	// 512 x 512 to fit 256: a factor of 2, each pixel the mean of four
	Image big;
	big.width = big.height = 512;
	big.rgba.resize(512u * 512u * 4);
	for (int y = 0; y < 512; y++)
		for (int x = 0; x < 512; x++) {
			uint8_t *p = &big.rgba[(static_cast<size_t>(y) * 512 + static_cast<size_t>(x)) * 4];
			p[0] = (x % 2 == 0) ? 0 : 200;   // alternating columns: the mean is 100
			p[1] = 50;
			p[2] = 50;
			p[3] = 255;
		}
	const Image half = downscale_box(big, 256, 256);
	CHECK_EQ(half.width, 256);
	CHECK_EQ(half.height, 256);
	CHECK_EQ(half.rgba[0], 100);
	CHECK_EQ(half.rgba[1], 50);
	CHECK_EQ(half.rgba[3], 255);

	// 1920 x 1080 into 960 x 540: exactly 2
	Image art;
	art.width = 1920;
	art.height = 1080;
	art.rgba.assign(1920u * 1080u * 4, 255);
	const Image fit = downscale_box(art, 960, 540);
	CHECK_EQ(fit.width, 960);
	CHECK_EQ(fit.height, 540);

	// a transparent pixel does not bleed its colour into the mean
	Image edge;
	edge.width = edge.height = 2;
	edge.rgba = {255, 0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0};
	const Image one = downscale_box(edge, 1, 1);
	CHECK_EQ(one.rgba[0], 255);
	CHECK_EQ(one.rgba[1], 0);
	CHECK_EQ(one.rgba[3], 63);
}

TEST(an_icon_is_fetched_decoded_smaller_and_uploaded_once) {
	PictureRig rig;
	Picture p = rig.cache->icon(kLanternPkg, "r1");
	CHECK(p.loading);
	CHECK_EQ(p.texture, 0u);
	CHECK(rig.wait([&] { return rig.cache->icon(kLanternPkg, "r1").texture != 0; }));
	p = rig.cache->icon(kLanternPkg, "r1");
	CHECK(p.texture != 0);
	CHECK(!p.loading);
	CHECK_EQ(p.width, 256);   // the fixture is 256 x 256: it fits as it is
	CHECK_EQ(rig.host.created.size(), 1u);
	// asked for again: the same texture, no new request
	const size_t asked = rig.source->submitted.size();
	for (int i = 0; i < 5; i++) {
		rig.frame();
		CHECK_EQ(rig.cache->icon(kLanternPkg, "r1").texture, p.texture);
	}
	CHECK_EQ(rig.source->submitted.size(), asked);
	CHECK_EQ(rig.host.created.size(), 1u);
	// it went to the right route
	CHECK_EQ(rig.source->submitted[0].path, "installs/icon?path=%2Fdata%2Fdebrid-manager%2Fdownloads%2FLantern.Keeper%2FLantern.Keeper.pkg");
}

TEST(a_new_revision_fetches_again_and_frees_the_old_picture) {
	PictureRig rig;
	rig.cache->icon(kLanternPkg, "r1");
	CHECK(rig.wait([&] { return rig.cache->icon(kLanternPkg, "r1").texture != 0; }));
	const std::uint32_t first = rig.cache->icon(kLanternPkg, "r1").texture;
	Picture p = rig.cache->icon(kLanternPkg, "r2");
	CHECK(p.loading);
	CHECK_EQ(rig.host.destroyed.size(), 1u);
	CHECK_EQ(rig.host.destroyed[0], first);
	CHECK(rig.wait([&] { return rig.cache->icon(kLanternPkg, "r2").texture != 0; }));
	CHECK(rig.cache->icon(kLanternPkg, "r2").texture != first);
}

TEST(a_missing_icon_is_none_and_not_asked_again) {
	PictureRig rig;
	const char *nothing = "/data/debrid-manager/downloads/No.Such/Thing.pkg";
	rig.cache->icon(nothing, "r1");
	for (int i = 0; i < 10; i++)
		rig.frame();
	const Picture p = rig.cache->icon(nothing, "r1");
	CHECK_EQ(p.texture, 0u);
	CHECK(!p.loading);
	const size_t asked = rig.source->submitted.size();
	for (int i = 0; i < 20; i++) {
		rig.frame();
		rig.cache->icon(nothing, "r1");
	}
	CHECK_EQ(rig.source->submitted.size(), asked);
}

TEST(art_is_pic1_and_falls_back_to_pic0) {
	PictureRig rig;
	// Tidal Vault has both: pic1 is what is shown
	rig.cache->art(kTidal);
	CHECK(rig.wait([&] { return rig.cache->art(kTidal).texture != 0; }));
	CHECK_EQ(rig.source->submitted.size(), 1u);
	CHECK(rig.source->submitted[0].path.find("kind=pic1") != std::string::npos);
	CHECK_EQ(rig.cache->art(kTidal).width, 960);
	CHECK_EQ(rig.cache->art(kTidal).height, 540);
	// Neon District has only pic0
	const char *neon = "/data/debrid-manager/downloads/Neon.District.PS5/Neon.District";
	rig.cache->art(neon);
	CHECK(rig.wait([&] { return rig.cache->art(neon).texture != 0; }));
	bool tried_pic1 = false, tried_pic0 = false;
	for (const Request &r : rig.source->submitted) {
		if (r.path.find("Neon.District") == std::string::npos)
			continue;
		tried_pic1 |= r.path.find("kind=pic1") != std::string::npos;
		tried_pic0 |= r.path.find("kind=pic0") != std::string::npos;
	}
	CHECK(tried_pic1 && tried_pic0);
	// none at all: no picture, no more asking
	const char *bare = "/data/debrid-manager/downloads/Bare/Bare";
	rig.cache->art(bare);
	for (int i = 0; i < 10; i++)
		rig.frame();
	CHECK_EQ(rig.cache->art(bare).texture, 0u);
	CHECK(!rig.cache->art(bare).loading);
}

TEST(at_most_two_requests_are_in_flight) {
	PictureRig rig;
	rig.service->slow("installs/icon", 1.0);
	const char *paths[] = {"/d/a/Lantern.Keeper.pkg", "/d/b/Lantern.Keeper.Update.pkg", "/d/c/Hollow.Crown.pkg", "/d/d/Ember.Frontier.pkg"};
	for (const char *path : paths)
		rig.cache->icon(path, "r1");
	CHECK_EQ(rig.source->submitted.size(), 2u);
	CHECK_EQ(rig.cache->in_flight(), 2);
	// they finish; the others are asked for when they are looked at again
	CHECK(rig.wait([&] { return rig.cache->in_flight() == 0; }));
	for (const char *path : paths)
		rig.cache->icon(path, "r1");
	CHECK(rig.source->submitted.size() > 2u);
}

TEST(the_cache_frees_the_pictures_asked_for_longest_ago) {
	PictureRig rig;
	// five art pictures: only kMaxArt stay
	const char *names[] = {"/d/Tidal.Vault", "/d/Neon.District", "/d/Tidal.Vault", "/e/Tidal.Vault", "/f/Tidal.Vault", "/g/Tidal.Vault"};
	(void)names;
	for (int k = 0; k < 5; k++) {
		const std::string path = "/x" + std::to_string(k) + "/Tidal.Vault";
		rig.cache->art(path);
		CHECK(rig.wait([&] { return rig.cache->art(path).texture != 0; }));
		for (int i = 0; i < 3; i++)
			rig.frame();   // not asked for any more: it ages
	}
	CHECK(rig.cache->textures() <= static_cast<size_t>(ImageCache::kMaxArt));
	CHECK(rig.host.destroyed.size() >= 2u);
}

TEST(a_picture_that_is_not_a_png_is_none) {
	PictureRig rig;
	// the fixture icon-Broken.pkg.png holds text: the service sends it, the decoder refuses it, the card keeps its glyph
	rig.cache->icon("/d/Broken.pkg", "r1");
	for (int i = 0; i < 40; i++) {
		rig.frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(3));
	}
	const Picture p = rig.cache->icon("/d/Broken.pkg", "r1");
	CHECK_EQ(p.texture, 0u);
	CHECK(!p.loading);
	CHECK(rig.host.created.empty());
	const size_t asked = rig.source->submitted.size();
	for (int i = 0; i < 20; i++) {
		rig.frame();
		rig.cache->icon("/d/Broken.pkg", "r1");
	}
	CHECK_EQ(rig.source->submitted.size(), asked);
}

// ---------- the final review: a picture that cannot be had is not asked for every few seconds ----------

namespace {

// A picture header that claims a size and nothing else: the decoder reads the size first
std::string header_only_png(uint32_t width, uint32_t height) {
	std::string png = "\x89PNG\r\n\x1a\n";
	auto be32 = [&](uint32_t v) {
		for (int shift = 24; shift >= 0; shift -= 8)
			png.push_back(static_cast<char>((v >> shift) & 255));
	};
	be32(13);
	png += "IHDR";
	be32(width);
	be32(height);
	png += std::string("\x08\x06\x00\x00\x00", 5);
	be32(0);
	be32(0);
	png += "IEND";
	be32(0);
	return png;
}

int requests_for(PictureRig &rig, const std::string &part) {
	int n = 0;
	for (const Request &r : rig.source->submitted)
		if (r.path.find(part) != std::string::npos)
			n++;
	return n;
}

} // namespace

TEST(a_picture_too_large_to_fetch_is_not_asked_for_again) {
	PictureRig rig;
	rig.source->respond([](const Request &) {
		FixedSource::Answer a;
		a.reply.ok = false;
		a.reply.too_large = true;
		a.reply.error = "The service's answer is too large";
		return std::optional<FixedSource::Answer>(a);
	});
	const char *game = "/data/debrid-manager/downloads/Huge.Art/Huge";
	rig.cache->art(game);
	for (int i = 0; i < 10; i++)
		rig.frame();
	// pic1 was too large: pic0 is tried once, and then it is Absent
	CHECK_EQ(requests_for(rig, "kind=pic1"), 1);
	CHECK_EQ(requests_for(rig, "kind=pic0"), 1);
	for (int i = 0; i < 120; i++) {   // 10 minutes of looking at it
		rig.cache->update(5.0f);
		rig.router->pump();
		rig.cache->art(game);
	}
	CHECK_EQ(rig.source->submitted.size(), 2u);
	CHECK_EQ(rig.cache->art(game).texture, 0u);
	CHECK(!rig.cache->art(game).loading);
	// an icon: one request, never again
	rig.cache->icon("/d/Huge.pkg", "r1");
	for (int i = 0; i < 10; i++)
		rig.frame();
	for (int i = 0; i < 120; i++) {
		rig.cache->update(5.0f);
		rig.cache->icon("/d/Huge.pkg", "r1");
	}
	CHECK_EQ(requests_for(rig, "installs/icon"), 1);
}

TEST(a_service_that_did_not_answer_is_asked_again_after_20_seconds_and_one_that_refused_after_5_minutes) {
	PictureRig rig;
	bool unreachable = true;
	rig.source->respond([&unreachable](const Request &) {
		FixedSource::Answer a;
		a.reply.ok = false;
		a.reply.unreachable = unreachable;
		a.reply.status = unreachable ? 0 : 500;
		a.reply.error = "no";
		return std::optional<FixedSource::Answer>(a);
	});
	rig.cache->icon("/d/A.pkg", "r1");
	for (int i = 0; i < 5; i++)
		rig.frame();
	CHECK_EQ(requests_for(rig, "installs/icon"), 1);
	rig.cache->update(10.0f);
	rig.cache->icon("/d/A.pkg", "r1");
	CHECK_EQ(requests_for(rig, "installs/icon"), 1);   // 10 s: not yet
	rig.cache->update(11.0f);
	rig.cache->icon("/d/A.pkg", "r1");
	CHECK_EQ(requests_for(rig, "installs/icon"), 2);   // past 20 s
	// the service answered, with an error
	unreachable = false;
	rig.cache->icon("/d/B.pkg", "r1");
	for (int i = 0; i < 5; i++)
		rig.frame();
	const int asked = requests_for(rig, "installs/icon");
	for (int i = 0; i < 20; i++) {   // 100 s
		rig.cache->update(5.0f);
		rig.router->pump();
		rig.cache->icon("/d/B.pkg", "r1");
	}
	CHECK_EQ(requests_for(rig, "installs/icon"), asked);
	for (int i = 0; i < 40; i++) {   // another 200 s: past 5 minutes
		rig.cache->update(5.0f);
		rig.router->pump();
		rig.cache->icon("/d/B.pkg", "r1");
	}
	CHECK(requests_for(rig, "installs/icon") > asked);
}

TEST(a_picture_above_the_decode_limit_is_refused_and_not_asked_for_again) {
	PictureRig rig;
	const std::string icon = header_only_png(1025, 1025), art = header_only_png(8000, 8000);
	rig.source->respond([&](const Request &r) {
		FixedSource::Answer a;
		a.reply.ok = true;
		a.reply.status = 200;
		a.reply.body = r.path.find("installs/art") == 0 ? art : icon;
		return std::optional<FixedSource::Answer>(a);
	});
	rig.cache->icon("/d/Big.pkg", "r1");
	rig.cache->art("/d/Big.Game/Big");
	for (int i = 0; i < 60; i++) {
		rig.frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(3));
	}
	CHECK(rig.host.created.empty());
	CHECK_EQ(rig.cache->icon("/d/Big.pkg", "r1").texture, 0u);
	CHECK_EQ(rig.cache->art("/d/Big.Game/Big").texture, 0u);
	CHECK(!rig.cache->icon("/d/Big.pkg", "r1").loading);
	CHECK(!rig.cache->art("/d/Big.Game/Big").loading);
	const size_t asked = rig.source->submitted.size();
	for (int i = 0; i < 100; i++) {
		rig.cache->update(5.0f);
		rig.router->pump();
		rig.cache->icon("/d/Big.pkg", "r1");
		rig.cache->art("/d/Big.Game/Big");
	}
	CHECK_EQ(rig.source->submitted.size(), asked);
}

TEST(a_destroyed_cache_gives_its_textures_back) {
	FakeHost host;
	{
		std::shared_ptr<FixtureService> service = std::make_shared<FixtureService>(fixture_dir());
		Snapshot s;
		s.daemon.state = DaemonState::Connected;
		auto source = std::make_shared<FixedSource>(s);
		source->respond([service](const Request &r) { return (*service)(r); });
		ResultRouter router(*source);
		ImageCache cache(router, &host);
		cache.icon(kLanternPkg, "r1");
		for (int i = 0; i < 400 && cache.icon(kLanternPkg, "r1").texture == 0; i++) {
			source->tick(0.05);
			router.pump();
			cache.update(0.05f);
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		CHECK_EQ(host.created.size(), 1u);
	}
	CHECK_EQ(host.destroyed.size(), 1u);
}

TEST(m2_is_selectable_before_homebrew_exists_and_keeps_focus_when_usb_changes) {
	const auto data = parse(R"({"available":true,"selected":"/mnt/ext1/homebrew","destinations":[
		{"label":"Internal storage","path":"/data/homebrew","image_path":"/data/debrid-manager/installations"},
		{"label":"Extended storage","path":"/mnt/ext0/homebrew","image_path":"/mnt/ext0/data/debrid-manager/installations"},
		{"label":"M.2 storage","exists":false,"path":"/mnt/ext1/homebrew","image_path":"/mnt/ext1/data/debrid-manager/installations"}]})");
	for (bool images : {false, true}) {
		auto before = parse_destinations(data, images);
		CHECK_EQ(selected_index(before), 2);
		CHECK_EQ(before.drives[2].label, "M.2 storage");
		CHECK_EQ(before.drives[2].path, images ? "/mnt/ext1/data/debrid-manager/installations" : "/mnt/ext1/homebrew");
		auto after = before;
		after.drives.erase(after.drives.begin() + 1);
		CHECK_EQ(follow_drive(before, 2, after), 1);
		CHECK_EQ(follow_drive(before, 1, after), -1);
	}
}

TEST(image_picker_uses_only_writable_installation_paths_from_the_service) {
	const auto data = parse(R"({"available":true,"selected":"/mnt/ext1/homebrew","destinations":[
		{"path":"/data/homebrew","image_path":"/data/debrid-manager/installations"},
		{"path":"/mnt/ext1/homebrew","image_path":"/mnt/ext1/data/debrid-manager/installations"},
		{"path":"/mnt/usb0/homebrew","image_path":"/mnt/usb0/data/debrid-manager/installations","read_only":true},
		{"path":"/mnt/usb1/homebrew"}]})");
	const auto drives = parse_destinations(data, true);
	CHECK_EQ(drives.drives.size(), size_t(2));
	CHECK_EQ(selected_index(drives), 1);
	CHECK_EQ(drives.selected, "/mnt/ext1/data/debrid-manager/installations");
	CHECK_EQ(parse_destinations(data).drives.size(), size_t(4));
	auto changed = drives;
	changed.drives.erase(changed.drives.begin());
	CHECK_EQ(follow_drive(drives, 1, changed), 0);
	CHECK_EQ(follow_drive(drives, 0, changed), -1);
	CHECK_EQ(follow_drive(changed, -1, drives), -1);
	CHECK_EQ(api::installs_destinations(true).path, "installs/destinations?images=1");
}

TEST_MAIN()
