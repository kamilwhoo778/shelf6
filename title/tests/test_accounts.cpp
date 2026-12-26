// Settings > Accounts' wording (what each provider's account says), the date and drive text, the release notes and the
// staged notices.
#include "accounts.hpp"
#include "check.hpp"
#include "preferences.hpp"
#include "text_doc.hpp"

#include <cstdlib>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <sstream>

using namespace dm;

namespace {

std::string fixture(const std::string &name) {
	const char *dir = std::getenv("DM_FIXTURES");
	std::ifstream file(std::string(dir ? dir : ".") + "/" + name, std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

Snapshot with_status(const std::string &file) {
	Snapshot s;
	s.seq = 1;
	s.at_ms = 1000;
	s.daemon.state = DaemonState::Connected;
	s.status.value = json::parse(fixture(file)).value;
	s.status.at_ms = 1000;
	return s;
}

} // namespace

TEST(dates_from_unix_time_and_iso_text) {
	CHECK_EQ(format_iso_date(0), "");
	CHECK_EQ(format_iso_date(-5), "");
	CHECK_EQ(format_iso_date(1), "1970-01-01");
	CHECK_EQ(format_iso_date(86400 * 365), "1971-01-01");
	CHECK_EQ(format_iso_date(951782400), "2000-02-29");         // a leap day
	CHECK_EQ(format_iso_date(1807747200), "2027-04-15");
	CHECK_EQ(format_iso_date(1798761599), "2026-12-31");   // the last second of the year
	CHECK_EQ(format_iso_date(1798761600), "2027-01-01");
	CHECK_EQ(iso_date_of("2027-03-14T00:00:00+00:00"), "2027-03-14");
	CHECK_EQ(iso_date_of("2027-03-14"), "2027-03-14");
	CHECK_EQ(iso_date_of(""), "");
	CHECK_EQ(iso_date_of("tomorrow"), "");
	CHECK_EQ(iso_date_of("2027/03/14"), "");
}

TEST(a_signed_in_torbox_account_shows_its_name_and_plan_end) {
	const Snapshot s = with_status("status-accounts.json");
	const Account a = account_for(s, SectionId::TorBox);
	CHECK(a.known);
	CHECK(a.signed_in);
	CHECK(a.available);
	CHECK_EQ(a.name, "maya@example.org");
	CHECK_EQ(a.headline, "Signed in as maya@example.org");
	CHECK_EQ(a.expiry, "2027-03-14");
	CHECK_EQ(a.detail, "Plan until 2027-03-14");
	CHECK_EQ(a.title, "TorBox");
	CHECK_EQ(a.id, "torbox");
}

TEST(a_signed_out_provider_and_one_this_build_cannot_sign_in_to) {
	const Snapshot s = with_status("status-accounts.json");
	const Account rd = account_for(s, SectionId::RealDebrid);
	CHECK(!rd.signed_in);
	CHECK(rd.available);
	CHECK_EQ(rd.headline, "Not signed in");
	CHECK_EQ(rd.detail, "");
	const Account pm = account_for(s, SectionId::Premiumize);
	CHECK(!pm.signed_in);
	CHECK(!pm.available);
	CHECK_EQ(pm.headline, "Not available in this build");
	CHECK(pm.detail.find("Premiumize") != std::string::npos);
	// a signed-in provider is never reported unavailable
	Snapshot t = with_status("status-signed-in-users.json");
	CHECK(account_for(t, SectionId::Premiumize).available);
}

TEST(real_debrid_and_premiumize_accounts_say_whether_downloads_work) {
	const Snapshot s = with_status("status-signed-in-users.json");
	const Account rd = account_for(s, SectionId::RealDebrid);
	CHECK_EQ(rd.headline, "Signed in as mayal");
	CHECK_EQ(rd.plan, "Premium");
	CHECK_EQ(rd.expiry, "2027-01-09");
	CHECK_EQ(rd.detail, "Premium until 2027-01-09");
	const Account pm = account_for(s, SectionId::Premiumize);
	CHECK_EQ(pm.plan, "Free account");
	CHECK_EQ(pm.expiry, "");
	CHECK_EQ(pm.note, "Downloads need a premium account");
	CHECK_EQ(pm.detail, "Free account  \xC2\xB7  Downloads need a premium account");
	// Premiumize premium: the date comes from premium_until
	Snapshot t = s;
	t.status.value = json::parse(R"({"providers":{"premiumize":{"logged_in":true,"user":{"name":"jo","premium":true,"premium_until":1807747200}}}})").value;
	CHECK_EQ(account_for(t, SectionId::Premiumize).detail, "Premium until 2027-04-15");
	// Real-Debrid free account
	t.status.value = json::parse(R"({"providers":{"realdebrid":{"logged_in":true,"user":{"name":"jo","type":"free","expires":""}}}})").value;
	const Account free_rd = account_for(t, SectionId::RealDebrid);
	CHECK_EQ(free_rd.plan, "Free account");
	CHECK_EQ(free_rd.note, "Downloads need a premium account");
}

TEST(an_alldebrid_account_shows_its_plan) {
	const Account a = account_for(with_status("status-signed-in-users.json"), SectionId::AllDebrid);
	CHECK_EQ(a.title, "AllDebrid");
	CHECK_EQ(a.headline, "Signed in as maya.ad");
	CHECK_EQ(a.detail, "Premium until 2030-01-01");
	Snapshot t = with_status("status-signed-in-users.json");
	t.status.value = json::parse(R"({"providers":{"alldebrid":{"logged_in":true,"user":{"name":"jo","premium":true,"trial":true,"premium_until":1893456000}}}})").value;
	CHECK_EQ(account_for(t, SectionId::AllDebrid).detail, "Free trial until 2030-01-01");
	t.status.value = json::parse(R"({"providers":{"alldebrid":{"logged_in":true,"user":{"name":"jo","premium":false,"trial":false,"premium_until":0}}}})").value;
	CHECK_EQ(account_for(t, SectionId::AllDebrid).detail, "Free account  \xC2\xB7  Downloads need a premium account");
}

TEST(an_account_without_user_details_still_reads_well) {
	Snapshot s = with_status("status-signed-in.json");   // signed in, user null
	const Account a = account_for(s, SectionId::TorBox);
	CHECK(a.signed_in);
	CHECK_EQ(a.headline, "Signed in");
	CHECK_EQ(a.detail, "Checking the account");   // the service is still asking who it is
	CHECK(!a.refused);
	s.status.value = json::parse(R"({"providers":{"torbox":{"logged_in":true,"user":null,"user_error":"TorBox refused the key"}}})").value;
	CHECK_EQ(account_for(s, SectionId::TorBox).detail, "TorBox refused the key");
}

TEST(a_refused_account_asks_for_a_new_sign_in) {
	Snapshot s = with_status("status-signed-in.json");
	s.status.value = json::parse(R"({"providers":{"alldebrid":{"logged_in":true,"refused":true,"user":null,"user_error":"the key is not valid"}}})").value;
	const Account a = account_for(s, SectionId::AllDebrid);
	CHECK(a.signed_in && a.refused);
	CHECK_EQ(a.headline, "Sign in again");
	CHECK_EQ(a.detail, "AllDebrid no longer accepts this console's sign-in.");
	// also when the account's name is still known
	s.status.value = json::parse(R"({"providers":{"torbox":{"logged_in":true,"refused":true,"user":{"name":"maya","expires":"2027-03-14T00:00:00Z"}}}})").value;
	CHECK_EQ(account_for(s, SectionId::TorBox).headline, "Sign in again");
	// a service that is signed out is not refused, whatever it says
	s.status.value = json::parse(R"({"providers":{"torbox":{"logged_in":false,"refused":true}}})").value;
	CHECK(!account_for(s, SectionId::TorBox).refused);
	CHECK_EQ(account_for(s, SectionId::TorBox).headline, "Not signed in");
}

TEST(before_the_first_answer_nothing_is_claimed) {
	Snapshot s;
	const Account a = account_for(s, SectionId::TorBox);
	CHECK(!a.known);
	CHECK(!a.signed_in);
	CHECK_EQ(a.headline, "Checking...");
	CHECK_EQ(accounts_of(s).size(), static_cast<size_t>(4));
	CHECK_EQ(account_for(s, SectionId::Downloads).id, "");
}

TEST(the_four_providers_come_in_rail_order) {
	const std::vector<Account> all = accounts_of(with_status("status-accounts.json"));
	CHECK_EQ(all.size(), static_cast<size_t>(4));
	CHECK_EQ(all[0].id, "torbox");
	CHECK_EQ(all[1].id, "realdebrid");
	CHECK_EQ(all[2].id, "premiumize");
	CHECK_EQ(all[3].id, "alldebrid");
}

TEST(sign_in_words) {
	CHECK(signin_help(SectionId::TorBox).find("torbox.app") != std::string::npos);
	CHECK(signin_help(SectionId::RealDebrid).find("real-debrid.com/device") != std::string::npos);
	CHECK(signin_help(SectionId::Premiumize).find("premiumize.me/device") != std::string::npos);
	CHECK_EQ(signin_help(SectionId::AllDebrid), "You get a code to enter on alldebrid.com/pin, or a QR code to scan with your phone. Once you approve it there, AllDebrid gives this console its own key.");
	CHECK_EQ(device_site(SectionId::AllDebrid), "alldebrid.com/pin");
	CHECK_EQ(signin_help(SectionId::Settings), "");
	CHECK_EQ(device_site(SectionId::RealDebrid), "real-debrid.com/device");
	CHECK_EQ(display_address("https://www.premiumize.me/device?user_code=X"), "premiumize.me/device?user_code=X");
	CHECK_EQ(display_address("https://tor.box/link"), "tor.box/link");
	CHECK_EQ(display_address("torbox.app"), "torbox.app");
}

TEST(drives_and_uptime_are_named_in_plain_words) {
	CHECK_EQ(drive_label(""), "Destination");
	CHECK_EQ(drive_label("/data/debrid-manager/downloads"), "Internal storage");
	CHECK_EQ(drive_label("/mnt/usb0/PS5"), "USB 0");
	CHECK_EQ(drive_label("/mnt/usb12"), "USB 12");
	CHECK_EQ(drive_label("/mnt/ext1/games"), "Extended drive 1");
	CHECK_EQ(drive_label("/mnt/usbstick"), "Internal storage");   // no number: not a drive the service names
	CHECK_EQ(format_uptime(0), "0 s");
	CHECK_EQ(format_uptime(45), "45 s");
	CHECK_EQ(format_uptime(125), "2 min");
	CHECK_EQ(format_uptime(3 * 3600 + 12 * 60 + 9), "3 h 12 min");
	CHECK_EQ(format_uptime(2 * 86400 + 4 * 3600), "2 d 4 h");
	CHECK_EQ(format_uptime(-3), "0 s");
}

TEST(release_notes_are_title_then_bullets) {
	const ReleaseNotes n = parse_release_notes("Debrid Manager 2.0.0\n\n- A full-screen app.\n- Sign in with a code.\n\n");
	CHECK_EQ(n.title, "Debrid Manager 2.0.0");
	CHECK_EQ(n.lines.size(), static_cast<size_t>(2));
	CHECK_EQ(n.lines[0], "- A full-screen app.");
	CHECK(!n.empty());
	CHECK(parse_release_notes("").empty());
	CHECK(parse_release_notes("Only a title\n").empty());
	CHECK_EQ(parse_release_notes("Only a title\n").title, "Only a title");
	// windows line ends and tabs
	const ReleaseNotes w = parse_release_notes("T\r\n\r\n- one\r\n- two\tcolumns\r\n");
	CHECK_EQ(w.lines.size(), static_cast<size_t>(2));
	CHECK_EQ(w.lines[1], "- two  columns");
	// the file that ships
	const char *dir = std::getenv("DM_REPO");
	if (dir) {
		std::string text;
		CHECK(read_whole_file(std::string(dir) + "/release-notes.txt", text));
		const ReleaseNotes real = parse_release_notes(text);
		CHECK(!real.title.empty());
		CHECK(!real.empty());
	}
}

TEST(notices_are_read_from_the_title_folder) {
	const char *tmp = std::getenv("DM_TMP");
	const std::string root = std::string(tmp ? tmp : ".") + "/notices-" + std::to_string(::getpid());
	mkdir(root.c_str(), 0777);
	mkdir((root + "/licenses").c_str(), 0777);
	mkdir((root + "/assets").c_str(), 0777);
	CHECK(write_file_atomic(root + "/licenses/README.txt", "Debrid Manager - legal use\nline two\n").empty());
	CHECK(write_file_atomic(root + "/assets/NOTICES.txt", "Assets\n").empty());
	bool missing = true;
	const std::vector<std::string> lines = notice_lines(root, &missing);
	CHECK(!missing);
	CHECK(!lines.empty());
	CHECK_EQ(lines.empty() ? std::string() : lines[0], "== Legal notice and parts ==");
	bool legal = false, assets = false, qr = false;
	for (const std::string &l : lines) {
		legal |= l == "Debrid Manager - legal use";
		assets |= l == "== Assets ==";
		qr |= l.find("qrcodegen") != std::string::npos;
	}
	CHECK(legal);
	CHECK(assets);
	CHECK(!qr);   // that file was not staged here
	bool none = false;
	CHECK(notice_lines(root + "/nowhere", &none).empty());
	CHECK(none);
}

TEST_MAIN()
