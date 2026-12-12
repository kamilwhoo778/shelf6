// The shell's logic without a GPU: section cycling, the back button, the status strip and startup texts,
// aggregate progress, toasts, smoothing and the scripted data source.
#include "check.hpp"
#include "shell_model.hpp"
#include "source.hpp"

#include <cmath>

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

TEST(sections_cycle_and_step) {
	CHECK_EQ(kSectionCount, 6);
	CHECK(cycle_section(SectionId::TorBox, 1) == SectionId::RealDebrid);
	CHECK(cycle_section(SectionId::Settings, 1) == SectionId::TorBox);
	CHECK(cycle_section(SectionId::TorBox, -1) == SectionId::Settings);
	CHECK(cycle_section(SectionId::Downloads, -1) == SectionId::Premiumize);
	CHECK(cycle_section(SectionId::Downloads, 6) == SectionId::Downloads);
	CHECK(cycle_section(SectionId::Downloads, -13) == SectionId::Premiumize);
	// the rail stops at its ends
	CHECK(step_section(SectionId::TorBox, -1) == SectionId::TorBox);
	CHECK(step_section(SectionId::Settings, 1) == SectionId::Settings);
	CHECK(step_section(SectionId::Install, 1) == SectionId::Settings);
	// order and labels are the spec's
	const char *labels[] = {"TorBox", "Real-Debrid", "Premiumize", "Downloads", "Install", "Settings"};
	for (int i = 0; i < kSectionCount; i++)
		CHECK_EQ(std::string(section_label(static_cast<SectionId>(i))), std::string(labels[i]));
	CHECK_EQ(std::string(provider_id(SectionId::RealDebrid)), std::string("realdebrid"));
	CHECK(provider_id(SectionId::Downloads) == nullptr);
	CHECK(is_provider(SectionId::Premiumize) && !is_provider(SectionId::Install));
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
	d.reason = "No payload loader is running (port 9021). Start one, then choose Try again.";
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

TEST(downloads_progress_adds_up_active_jobs) {
	Snapshot s = connected_snapshot();
	CHECK(!aggregate_progress(s).known);
	s.jobs.value = parse_or_die(
	    "{\"jobs\":[{\"state\":\"downloading\",\"total\":1000,\"done\":250},"
	    "{\"state\":\"queued\",\"total\":3000,\"done\":0},"
	    "{\"state\":\"done\",\"total\":9999,\"done\":9999},"
	    "{\"state\":\"failed\",\"total\":500,\"done\":100},"
	    "{\"state\":\"unpacking\",\"total\":0,\"done\":0}]}");
	Progress p = aggregate_progress(s);
	CHECK_EQ(p.active, 2); // downloading and unpacking; the queued one is not active
	CHECK(p.known);
	CHECK(std::fabs(p.fraction - 0.25) < 1e-9); // 250 of 1000
	// a download that overshoots its total never pushes the ring past full
	s.jobs.value = parse_or_die("{\"jobs\":[{\"state\":\"downloading\",\"total\":100,\"done\":900}]}");
	CHECK(aggregate_progress(s).fraction == 1.0);
	s.jobs.value = parse_or_die("{\"jobs\":[{\"state\":\"paused\",\"total\":100,\"done\":50}]}");
	CHECK_EQ(aggregate_progress(s).active, 0);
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
