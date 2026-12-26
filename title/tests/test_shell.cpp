// The shell's logic without a GPU: section cycling, the back button, the status strip and startup texts,
// aggregate progress, toasts, smoothing and the scripted data source.
#include "check.hpp"
#include "shell_model.hpp"
#include "source.hpp"

#include <cmath>
#include <vector>

using namespace dm;

static Snapshot connected_snapshot() {
	Snapshot s;
	s.daemon.state = DaemonState::Connected;
	return s;
}

static json::Value parse_or_die(const char *text) {
	json::ParseResult r = json::parse(text);
	CHECK(r.ok);
	return r.value;
}

TEST(sections_step_on_the_rail_and_stop_at_its_ends) {
	CHECK_EQ(kSectionCount, 7);
	CHECK(step_section(SectionId::TorBox, 1) == SectionId::RealDebrid);
	// the rail stops at its ends (L1 and R1 no longer move it: see the tabs tests)
	CHECK(step_section(SectionId::TorBox, -1) == SectionId::TorBox);
	CHECK(step_section(SectionId::Settings, 1) == SectionId::Settings);
	CHECK(step_section(SectionId::Install, 1) == SectionId::Settings);
	// order and labels are the spec's
	const char *labels[] = {"TorBox", "Real-Debrid", "Premiumize", "AllDebrid", "Downloads", "Install", "Settings"};
	for (int i = 0; i < kSectionCount; i++)
		CHECK_EQ(std::string(section_label(static_cast<SectionId>(i))), std::string(labels[i]));
	CHECK_EQ(std::string(provider_id(SectionId::RealDebrid)), std::string("realdebrid"));
	CHECK(provider_id(SectionId::Downloads) == nullptr);
	CHECK(is_provider(SectionId::Premiumize) && is_provider(SectionId::AllDebrid) && !is_provider(SectionId::Install));
}

TEST(back_goes_one_level_at_a_time) {
	BackState s;
	CHECK(next_back(s) == BackAction::None);
	s.zone = Zone::Content;
	CHECK(next_back(s) == BackAction::FocusRail);
	s.section_depth = 2;
	CHECK(next_back(s) == BackAction::SectionBack);
	s.dialog_open = true;
	CHECK(next_back(s) == BackAction::CloseDialog);
	s.menu_open = true;
	CHECK(next_back(s) == BackAction::CloseMenu);
	// the menu wins over everything, also from the rail
	BackState r;
	r.menu_open = true;
	CHECK(next_back(r) == BackAction::CloseMenu);
}

TEST(sizes_and_speeds_read_plainly) {
	CHECK_EQ(format_bytes(0), std::string("0 B"));
	CHECK_EQ(format_bytes(999), std::string("999 B"));
	CHECK_EQ(format_bytes(1024), std::string("1.0 KB"));
	CHECK_EQ(format_bytes(1536), std::string("1.5 KB"));
	CHECK_EQ(format_bytes(37 * 1024), std::string("37.0 KB"));
	CHECK_EQ(format_bytes(812ll * 1024 * 1024), std::string("812 MB"));
	CHECK_EQ(format_bytes(1400ll * 1024 * 1024), std::string("1.4 GB"));
	CHECK_EQ(format_bytes(412ll * 1024 * 1024 * 1024), std::string("412 GB"));
	CHECK_EQ(format_bytes(3ll * 1024 * 1024 * 1024 * 1024), std::string("3.0 TB"));
	CHECK_EQ(format_bytes(-5), std::string("0 B"));
	CHECK_EQ(format_speed(0), std::string("0 B/s"));
	CHECK_EQ(format_speed(12ll * 1024 * 1024 + 400 * 1024), std::string("12.4 MB/s"));
	CHECK_EQ(format_free(412ll * 1024 * 1024 * 1024), std::string("412 GB free"));
	CHECK_EQ(format_free(-1), std::string(""));
	CHECK_EQ(format_eta(0), std::string(""));
	CHECK_EQ(format_eta(45), std::string("45s"));
	CHECK_EQ(format_eta(440), std::string("7m 20s"));
	CHECK_EQ(format_eta(7500), std::string("2h 5m"));
	CHECK_EQ(format_eta(100 * 3600), std::string(""));
}

TEST(strip_shows_the_service_state) {
	Snapshot s;
	s.daemon.state = DaemonState::Starting;
	StripText t = strip_text(s);
	CHECK_EQ(t.service, std::string("Starting the service"));
	CHECK(t.service_tone == Tone::Busy);
	CHECK(t.space.empty() && t.transfers.empty());

	s.daemon.state = DaemonState::Failed;
	t = strip_text(s);
	CHECK_EQ(t.service, std::string("Not running"));
	CHECK(t.service_tone == Tone::Bad);

	s = connected_snapshot();
	t = strip_text(s);
	CHECK_EQ(t.service, std::string("Connected"));
	CHECK(t.service_tone == Tone::Good);
	CHECK_EQ(t.transfers, std::string("No active transfers"));
	CHECK(!t.transfers_active);
	CHECK(t.space.empty()); // not known yet

	s.space.value = parse_or_die("{\"ok\":true,\"free\":442381631488}");
	s.space.at_ms = 5;
	s.summary.active = 2;
	s.summary.speed = 50ll * 1024 * 1024;
	t = strip_text(s);
	CHECK_EQ(t.space, std::string("412 GB free"));
	CHECK_EQ(t.transfers, std::string("2 active, 50.0 MB/s"));
	CHECK(t.transfers_active);
	s.summary.active = 1;
	s.summary.speed = 0;
	CHECK_EQ(strip_text(s).transfers, std::string("1 active"));
}

TEST(strip_carries_the_failed_replacement_warning) {
	Snapshot s = connected_snapshot();
	s.daemon.warning = "The Debrid Manager service could not be updated; the older version keeps running.";
	StripText t = strip_text(s);
	CHECK_EQ(t.warning, s.daemon.warning);
	CHECK_EQ(t.service, std::string("Connected"));
}

TEST(startup_text_is_plain_language) {
	DaemonStatus d;
	d.state = DaemonState::Starting;
	StartupText t = startup_text(d);
	CHECK(!t.failed && !t.done);
	CHECK_EQ(t.headline, std::string("Starting the Debrid Manager service"));
	d.state = DaemonState::Failed;
	d.reason = "The payload loader did not accept the Debrid Manager service. Start it again, then choose Try again.";
	t = startup_text(d);
	CHECK(t.failed);
	CHECK_EQ(t.detail, d.reason);
	d.reason.clear();
	CHECK(!startup_text(d).detail.empty());
	d.state = DaemonState::Connected;
	CHECK(startup_text(d).done);
	// no state leaves the headline empty
	for (DaemonState st : {DaemonState::Probing, DaemonState::Starting, DaemonState::Waiting, DaemonState::Connected, DaemonState::Replacing, DaemonState::Failed}) {
		d.state = st;
		CHECK(!startup_text(d).headline.empty());
	}
}

// ---------- loader help: the short startup screen, its two buttons, and the Getting started page ----------

static DaemonStatus no_loader_status() {
	DaemonStatus d;
	d.state = DaemonState::Failed;
	d.reason = kNoLoaderText;
	d.no_loader = true;
	return d;
}

TEST(startup_no_loader_says_it_shortly_and_offers_getting_started_and_try_again) {
	const DaemonStatus d = no_loader_status();
	const StartupText t = startup_text(d);
	CHECK(t.failed);
	CHECK_EQ(t.detail, std::string("Debrid Manager needs a background service, and can't find a payload loader to start it."));
	// the sentence is the whole message: no headline (so no red "could not start"), shown calmly
	CHECK(t.headline.empty());
	CHECK(t.calm);
	const std::vector<StartupButton> b = startup_buttons(d);
	CHECK_EQ(b.size(), (size_t)2);
	CHECK(b[0].action == StartupAction::GettingStarted && b[0].pad == StartupPad::Cross);   // the primary
	CHECK_EQ(std::string(b[0].label), std::string("Getting started"));
	CHECK(b[1].action == StartupAction::TryAgain && b[1].pad == StartupPad::Square);        // Cross is taken
	CHECK_EQ(std::string(b[1].label), std::string("Try again"));
}

TEST(startup_other_failures_keep_their_texts_and_their_one_button) {
	for (const char *reason : {"The Debrid Manager service is missing from this app", "The Debrid Manager service in this app is damaged",
	                           "The payload loader did not accept the Debrid Manager service. Start it again, then choose Try again.",
	                           "Another program uses port 8089", "The service did not start within 15 seconds"}) {
		DaemonStatus d;
		d.state = DaemonState::Failed;
		d.reason = reason;
		CHECK_EQ(startup_text(d).detail, std::string(reason));
		CHECK_EQ(startup_text(d).headline, std::string("Debrid Manager could not start"));   // today's headline, in the danger colour
		CHECK(!startup_text(d).calm);
		const std::vector<StartupButton> b = startup_buttons(d);
		CHECK_EQ(b.size(), (size_t)1);
		CHECK(b[0].action == StartupAction::TryAgain && b[0].pad == StartupPad::Cross);
	}
	// nothing to press while it is still going on
	for (DaemonState st : {DaemonState::Probing, DaemonState::Starting, DaemonState::Waiting, DaemonState::Connected, DaemonState::Replacing}) {
		DaemonStatus d = no_loader_status();
		d.state = st;
		CHECK(startup_buttons(d).empty());
	}
}

TEST(getting_started_page_carries_the_approved_words) {
	CHECK_EQ(std::string(getting_started_title()), std::string("Getting started"));
	const std::vector<std::string> lines = getting_started_lines();
	std::string all;
	for (const std::string &l : lines)
		all += l + "\n";
	CHECK(all.find("Debrid Manager runs its downloads in a small background service, and the console needs a payload loader to start it. "
	               "Most jailbreak setups include one.") != std::string::npos);
	CHECK(all.find("1. Run your jailbreak, so kstuff or etaHEN is active.") != std::string::npos);
	CHECK(all.find("2. Make sure an ELF loader is running on port 9021, such as elfldr, or etaHEN with its ELF loader turned on.") != std::string::npos);
	// the alternative is set apart (a note), and gives where its source goes
	size_t note = std::string::npos;
	for (size_t i = 0; i < lines.size(); i++)
		if (lines[i].compare(0, 2, "> ") == 0)
			note = i;
	CHECK(note != std::string::npos);
	if (note != std::string::npos) {
		CHECK(lines[note].find("Or add Debrid Manager to Payload Manager and let it load the service at start. Its source is "
		                       "gitlab.com/johninnld/debrid-manager-ps5/-/raw/main/payloads.json") != std::string::npos);
		CHECK(note > 2);   // after the steps
	}
}

TEST(startup_screen_getting_started_opens_the_page_and_circle_closes_it) {
	StartupScreen screen;
	const DaemonStatus d = no_loader_status();
	using E = StartupScreen::Event;
	CHECK(screen.update(d, false, false, false) == E::None);
	CHECK(screen.update(d, false, false, true) == E::None);       // Circle with no page open does nothing here
	CHECK(screen.update(d, true, false, false) == E::OpenGuide);  // Cross
	CHECK(screen.guide_open());
	CHECK(screen.update(d, true, true, false) == E::None);        // the page takes the pad: nothing behind it
	CHECK(screen.update(d, false, false, false) == E::None);
	CHECK(screen.update(d, false, false, true) == E::CloseGuide); // Circle
	CHECK(!screen.guide_open());
	CHECK(screen.update(d, true, false, false) == E::OpenGuide);  // and it opens again
}

TEST(startup_screen_try_again_is_square_with_no_loader_and_cross_otherwise) {
	using E = StartupScreen::Event;
	{
		StartupScreen screen;
		const DaemonStatus d = no_loader_status();
		CHECK(screen.update(d, false, true, false) == E::Retry);   // Square
		CHECK(!screen.guide_open());
	}
	{
		StartupScreen screen;
		DaemonStatus d;
		d.state = DaemonState::Failed;
		d.reason = "The Debrid Manager service in this app is damaged";
		CHECK(screen.update(d, false, true, false) == E::None);    // Square is not a button here
		CHECK(screen.update(d, true, false, false) == E::Retry);   // Cross
		CHECK(!screen.guide_open());
	}
	{
		StartupScreen screen;
		DaemonStatus d;   // nothing failed: no button
		d.state = DaemonState::Waiting;
		CHECK(screen.update(d, true, true, true) == E::None);
	}
}

TEST(startup_screen_the_page_closes_by_itself_when_the_screen_carries_on) {
	using E = StartupScreen::Event;
	for (DaemonState next : {DaemonState::Probing, DaemonState::Starting, DaemonState::Waiting, DaemonState::Connected, DaemonState::Replacing}) {
		StartupScreen screen;
		DaemonStatus d = no_loader_status();
		CHECK(screen.update(d, true, false, false) == E::OpenGuide);
		d.state = next;
		d.no_loader = false;
		d.reason.clear();
		CHECK(screen.update(d, false, false, false) == E::GuideEnded);
		CHECK(!screen.guide_open());
	}
	// a different failure ends it too: the page is only for the missing loader
	StartupScreen screen;
	DaemonStatus d = no_loader_status();
	CHECK(screen.update(d, true, false, false) == E::OpenGuide);
	d.no_loader = false;
	d.reason = "The payload loader did not accept the Debrid Manager service. Start it again, then choose Try again.";
	CHECK(screen.update(d, false, false, false) == E::GuideEnded);
}

// ---------- L1 / R1 belong to tabbed views: Settings' five pages, never the left menu ----------

// What the shell does with L1/R1 (kit/app.cpp update_shell and draw_hints ask exactly these functions): a section is whatever tabs() it reports
// and whether a dialog is open; the shell goes to tab_after() and the hint bar to tab_hint(). The sections that have tabs are those that say so.
struct FakeShellSection {
	SectionId id;
	Tabs tabs;       // none (count 0) unless the section has tabbed pages
	bool dialog = false;
};

// One frame of the shell, as app.cpp does it: R1 (+1) or L1 (-1) pressed with `zone`, returns where the pages and the rail are afterwards
struct ShellAfter {
	SectionId section;
	Zone zone;
	int page;
};
static ShellAfter press(std::vector<FakeShellSection> &sections, SectionId current, Zone zone, int delta) {
	FakeShellSection &s = sections[static_cast<size_t>(current)];
	const int target = tab_after(s.tabs, delta, s.dialog);
	if (target >= 0)
		s.tabs.index = target;   // goto_tab
	return {current, zone, s.tabs.index};
}

static std::vector<FakeShellSection> all_sections() {
	std::vector<FakeShellSection> v;
	for (int i = 0; i < kSectionCount; i++) {
		FakeShellSection s;
		s.id = static_cast<SectionId>(i);
		if (s.id == SectionId::Settings)
			s.tabs = Tabs{5, 0, "Switch page"};   // Accounts, Downloads, Display, Service and updates, About
		v.push_back(s);
	}
	return v;
}

TEST(tabs_in_settings_step_and_wrap_from_the_content_and_from_the_rail) {
	for (Zone zone : {Zone::Content, Zone::Rail}) {
		std::vector<FakeShellSection> sections = all_sections();
		ShellAfter a = press(sections, SectionId::Settings, zone, -1);   // L1 on the first page wraps to the last
		CHECK_EQ(a.page, 4);
		CHECK(a.section == SectionId::Settings);
		CHECK(a.zone == zone);
		a = press(sections, SectionId::Settings, zone, 1);               // R1 on the last page wraps to the first
		CHECK_EQ(a.page, 0);
		for (int expect : {1, 2, 3, 4, 0, 1})
			CHECK_EQ(press(sections, SectionId::Settings, zone, 1).page, expect);
		for (int expect : {0, 4, 3, 2, 1, 0})
			CHECK_EQ(press(sections, SectionId::Settings, zone, -1).page, expect);
	}
}

TEST(tabs_elsewhere_l1_and_r1_change_nothing) {
	for (SectionId id : {SectionId::TorBox, SectionId::RealDebrid, SectionId::Premiumize, SectionId::AllDebrid, SectionId::Downloads, SectionId::Install}) {
		for (Zone zone : {Zone::Content, Zone::Rail}) {
			std::vector<FakeShellSection> sections = all_sections();
			for (int delta : {1, -1}) {
				const ShellAfter a = press(sections, id, zone, delta);
				CHECK(a.section == id);      // the left menu stays where it was
				CHECK(a.zone == zone);       // and so does the focus
				CHECK_EQ(a.page, 0);
			}
			CHECK_EQ(tab_after(sections[static_cast<size_t>(id)].tabs, 1, false), -1);
			CHECK(tab_hint(sections[static_cast<size_t>(id)].tabs, false) == nullptr);
		}
	}
	CHECK_EQ(tab_after(Tabs{}, 1, false), -1);
	CHECK_EQ(tab_after(Tabs{1, 0, "Switch page"}, 1, false), -1);   // a single tab has nowhere to go
	CHECK_EQ(tab_after(Tabs{5, 2, "Switch page"}, 0, false), -1);
}

TEST(tabs_under_a_dialog_or_the_sign_in_card_l1_and_r1_do_nothing) {
	std::vector<FakeShellSection> sections = all_sections();
	sections[static_cast<size_t>(SectionId::Settings)].tabs.index = 2;
	sections[static_cast<size_t>(SectionId::Settings)].dialog = true;   // a confirmation, the picker, the viewer or the sign-in card
	for (Zone zone : {Zone::Content, Zone::Rail})
		for (int delta : {1, -1})
			CHECK_EQ(press(sections, SectionId::Settings, zone, delta).page, 2);
	CHECK(tab_hint(sections[static_cast<size_t>(SectionId::Settings)].tabs, true) == nullptr);
}

TEST(tabs_the_hint_says_switch_page_in_settings_and_nowhere_else) {
	const Tabs settings{5, 3, "Switch page"};
	CHECK_EQ(std::string(tab_hint(settings, false)), std::string("Switch page"));
	CHECK(tab_hint(settings, true) == nullptr);          // not while a dialog is open
	CHECK(tab_hint(Tabs{}, false) == nullptr);           // no tabs: no hint
	CHECK_EQ(std::string(Tabs{}.hint), std::string("Switch page"));
	// "Switch section" is gone from every hint: nothing in the shell's words says it
	const std::vector<FakeShellSection> sections = all_sections();
	for (const FakeShellSection &s : sections) {
		const char *h = tab_hint(s.tabs, false);
		CHECK(h == nullptr || std::string(h) != "Switch section");
	}
}

TEST(downloads_progress_adds_up_active_jobs) {
	Snapshot s = connected_snapshot();
	CHECK(!downloads_progress(s).known);
	s.jobs.value = parse_or_die(
	    "{\"jobs\":[{\"state\":\"downloading\",\"total\":1000,\"done\":250},"
	    "{\"state\":\"queued\",\"total\":3000,\"done\":0},"
	    "{\"state\":\"done\",\"total\":9999,\"done\":9999},"
	    "{\"state\":\"failed\",\"total\":500,\"done\":100},"
	    "{\"state\":\"unpacking\",\"total\":0,\"done\":0}]}");
	Progress p = downloads_progress(s);
	CHECK_EQ(p.active, 2); // downloading and unpacking; the queued one is not active
	CHECK(p.known);
	CHECK(std::fabs(p.fraction - 0.25) < 1e-9); // 250 of 1000
	// a download that overshoots its total never pushes the ring past full
	s.jobs.value = parse_or_die("{\"jobs\":[{\"state\":\"downloading\",\"total\":100,\"done\":900}]}");
	CHECK(downloads_progress(s).fraction == 1.0);
	s.jobs.value = parse_or_die("{\"jobs\":[{\"state\":\"paused\",\"total\":100,\"done\":50}]}");
	CHECK_EQ(downloads_progress(s).active, 0);
}

TEST(provider_sign_in_reads_the_status) {
	Snapshot s = connected_snapshot();
	CHECK(!any_provider_signed_in(s));
	s.status.value = parse_or_die(
	    "{\"providers\":{\"torbox\":{\"logged_in\":true},\"realdebrid\":{\"logged_in\":false},\"premiumize\":{}}}");
	CHECK(provider_signed_in(s, SectionId::TorBox));
	CHECK(!provider_signed_in(s, SectionId::RealDebrid));
	CHECK(!provider_signed_in(s, SectionId::Premiumize));
	CHECK(!provider_signed_in(s, SectionId::Downloads));
	// an older service does not say "refused"
	CHECK(!provider_refused(s, SectionId::TorBox));
	s.status.value = json::parse("{\"providers\":{\"torbox\":{\"logged_in\":true,\"refused\":true},\"realdebrid\":{\"logged_in\":false,\"refused\":true}}}").value;
	CHECK(provider_signed_in(s, SectionId::TorBox) && provider_refused(s, SectionId::TorBox));
	CHECK(!provider_refused(s, SectionId::RealDebrid) && !provider_refused(s, SectionId::AllDebrid) && !provider_refused(s, SectionId::Settings));
	CHECK(any_provider_signed_in(s));
}

TEST(toasts_slide_in_live_and_leave) {
	ToastQueue q;
	CHECK(q.empty());
	q.push("Done", ToastKind::Success, 2.0f);
	CHECK(ToastQueue::presence(q.items()[0]) == 0.0f);
	q.update(ToastQueue::kSlideIn);
	CHECK(ToastQueue::presence(q.items()[0]) == 1.0f);
	q.update(1.0f);
	CHECK(ToastQueue::presence(q.items()[0]) == 1.0f);
	q.update(0.5f); // 1.85 of 2.0 s: leaving
	const float leaving = ToastQueue::presence(q.items()[0]);
	CHECK(leaving > 0.0f && leaving < 1.0f);
	q.update(0.2f);
	CHECK(q.empty());
	// only three at a time: a fourth pushes the oldest out
	for (int i = 0; i < 4; i++)
		q.push("t" + std::to_string(i));
	CHECK_EQ(q.items().size(), size_t(3));
	CHECK_EQ(q.items()[0].text, std::string("t1"));
	CHECK_EQ(q.items()[2].text, std::string("t3"));
	q.dismiss_all();
	CHECK(q.empty());
}

TEST(light_easing_does_not_depend_on_the_frame_rate) {
	// one 0.6 s step and sixty 0.01 s steps land on the same place
	float a = 0.0f, b = 0.0f;
	a = ease_toward(a, 100.0f, 0.6f, 0.6f);
	for (int i = 0; i < 60; i++)
		b = ease_toward(b, 100.0f, 0.01f, 0.6f);
	CHECK(std::fabs(a - b) < 1e-3f);
	CHECK(std::fabs(a - 63.2f) < 0.1f); // 63% after one time constant
	CHECK(ease_toward(5.0f, 9.0f, 0.0f, 0.6f) == 5.0f);
	CHECK(ease_toward(5.0f, 9.0f, 1.0f, 0.0f) == 9.0f);
}

TEST(the_scripted_source_changes_on_time) {
	Snapshot a;
	a.daemon.state = DaemonState::Starting;
	Snapshot b = connected_snapshot();
	b.seq = 2;
	FixedSource source(a);
	source.at(1.0, b);
	CHECK(source.snapshot()->daemon.state == DaemonState::Starting);
	source.tick(0.5);
	CHECK(!source.snapshot()->connected());
	source.tick(0.5);
	CHECK(source.snapshot()->connected());
	CHECK_EQ(source.snapshot()->seq, uint64_t(2));
	// it records what the screens submit and refreshes
	CHECK_EQ(source.submit(api::jobs()), uint64_t(1));
	CHECK_EQ(source.submit(api::status()), uint64_t(2));
	CHECK_EQ(source.submitted.size(), size_t(2));
	source.retry();
	CHECK_EQ(source.retries, 1);
}

TEST_MAIN()
