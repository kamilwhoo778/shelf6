// The list on the left: which services it shows, where the app starts, and when it goes somewhere by itself
#include "check.hpp"
#include "rail.hpp"

#include <algorithm>
#include <string>

using namespace dm;

namespace {

using Kind = RailModel::Move::Kind;
using Items = std::vector<SectionId>;

constexpr SectionId kTorBox = SectionId::TorBox, kRealDebrid = SectionId::RealDebrid, kPremiumize = SectionId::Premiumize,
                    kAllDebrid = SectionId::AllDebrid, kDownloads = SectionId::Downloads, kInstall = SectionId::Install,
                    kSettings = SectionId::Settings, kSearch = SectionId::Search;

// What GET status says: these services hold a sign-in, `refused` of them an old one
Snapshot status(const Items &signed_in, int64_t at_ms = 1000, const Items &refused = {}) {
	std::string text = "{\"ok\":true,\"providers\":{";
	for (int i = 0; i < kSectionCount; i++) {
		const SectionId id = static_cast<SectionId>(i);
		if (!is_provider(id))
			continue;
		const auto in = [id](const Items &list) { return std::find(list.begin(), list.end(), id) != list.end(); };
		text += std::string(i ? "," : "") + "\"" + provider_id(id) + "\":{\"logged_in\":" + (in(signed_in) ? "true" : "false") +
		        ",\"refused\":" + (in(refused) ? "true" : "false") + "}";
	}
	Snapshot s;
	s.daemon.state = DaemonState::Connected;
	const json::ParseResult r = json::parse(text + "}}");
	CHECK(r.ok);
	s.status.value = r.value;
	s.status.at_ms = at_ms;
	return s;
}

Snapshot no_answer() {
	Snapshot s;
	s.daemon.state = DaemonState::Connected;
	return s;
}

bool goes_to(const RailModel::Move &m, SectionId id) { return m.kind == Kind::Section && m.section == id; }
bool stays(const RailModel::Move &m) { return m.kind == Kind::None; }

} // namespace

TEST(only_connected_services_are_shown_in_their_order) {
	RailModel rail(std::nullopt, kTorBox);
	rail.update(status({kAllDebrid, kTorBox}), rail.first());
	CHECK(rail.items() == (Items{kTorBox, kAllDebrid, kSearch, kDownloads, kInstall, kSettings}));
	CHECK_EQ(rail.services(), 2);
	CHECK_EQ(rail.index_of(kAllDebrid), 1);
	CHECK_EQ(rail.index_of(kSearch), 2);
	CHECK_EQ(rail.index_of(kDownloads), 3);
	CHECK_EQ(rail.index_of(kPremiumize), -1);
	rail.update(status({kTorBox, kRealDebrid, kPremiumize, kAllDebrid}, 2000), kTorBox);
	CHECK_EQ(rail.services(), 4);
	CHECK_EQ(static_cast<int>(rail.items().size()), kSectionCount - 1);
	rail.show_browse(true);
	CHECK_EQ(static_cast<int>(rail.items().size()), kSectionCount);
	CHECK(rail.step(kSearch, 1) == SectionId::Browse);
	CHECK(rail.step(SectionId::Browse, 1) == kDownloads);
	rail.update(status({kPremiumize}), SectionId::Browse);
	CHECK(rail.step(kSearch, 1) == SectionId::Browse);
	rail.show_browse(false);
	CHECK(rail.step(kSearch, 1) == kDownloads);
	RailModel restored(Items{kTorBox}, kTorBox, true);
	CHECK(restored.step(kSearch, 1) == SectionId::Browse);
}

TEST(no_account_opens_accounts) {
	RailModel rail(std::nullopt, kTorBox);
	CHECK(rail.update(status({}), rail.first()).kind == Kind::Accounts);
	CHECK(rail.items() == (Items{kDownloads, kInstall, kSettings}));
	CHECK_EQ(rail.services(), 0);
	// once: whoever goes to Downloads afterwards stays there
	CHECK(stays(rail.update(status({}), kSettings)));
	CHECK(stays(rail.update(status({}, 2000), kDownloads)));
	// also when the last run had none: the app starts there, and the answer gives the pad to the page
	RailModel again(Items{}, kTorBox);
	CHECK(again.ready());
	CHECK(again.first() == kSettings);
	CHECK(again.update(status({}), kSettings).kind == Kind::Accounts);
}

TEST(the_remembered_services_show_until_the_status_answers) {
	RailModel rail(Items{kTorBox, kAllDebrid}, kAllDebrid);
	CHECK(rail.ready());
	CHECK(rail.first() == kAllDebrid);
	CHECK(rail.items() == (Items{kTorBox, kAllDebrid, kSearch, kDownloads, kInstall, kSettings}));
	CHECK(stays(rail.update(no_answer(), kAllDebrid)));
	CHECK_EQ(rail.services(), 2);
	CHECK(stays(rail.update(status({kTorBox, kAllDebrid}), kAllDebrid)));
	CHECK_EQ(rail.services(), 2);
}

TEST(without_a_remembered_list_nothing_is_chosen) {
	RailModel rail(std::nullopt, kPremiumize);
	CHECK(!rail.ready());
	CHECK_EQ(rail.services(), 0);
	CHECK(rail.first() == kDownloads);
	CHECK(stays(rail.update(no_answer(), kDownloads)));
	CHECK(!rail.ready());
	// the last open service, when it is still there
	CHECK(goes_to(rail.update(status({kTorBox, kPremiumize}), kDownloads), kPremiumize));
	CHECK(rail.ready());
	CHECK(stays(rail.update(status({kTorBox, kPremiumize}), kPremiumize)));
	// else the first one
	RailModel other(std::nullopt, kTorBox);
	CHECK(goes_to(other.update(status({kRealDebrid, kAllDebrid}), kDownloads), kRealDebrid));
}

TEST(a_last_open_service_that_is_gone_gives_the_first_one) {
	RailModel rail(Items{kRealDebrid, kAllDebrid}, kTorBox);
	CHECK(rail.first() == kRealDebrid);
	// signed out from another device since the last run
	CHECK(goes_to(rail.update(status({kAllDebrid}), kRealDebrid), kAllDebrid));
}

TEST(a_refused_or_unreachable_service_stays) {
	const Items all{kTorBox, kAllDebrid, kSearch, kDownloads, kInstall, kSettings};
	RailModel rail(Items{kTorBox, kAllDebrid}, kAllDebrid);
	CHECK(stays(rail.update(status({kTorBox, kAllDebrid}, 1000, {kAllDebrid}), kAllDebrid)));
	CHECK(rail.items() == all);
	// the service does not answer: the last answer stays, with an error beside it
	Snapshot s = status({kTorBox, kAllDebrid});
	s.status.error = "timed out";
	CHECK(stays(rail.update(s, kAllDebrid)));
	CHECK(rail.items() == all);
	// it is being started again: no answer at all, and one that is no answer
	for (int i = 0; i < 100; i++)
		CHECK(stays(rail.update(no_answer(), kAllDebrid)));
	Snapshot odd = status({});
	odd.status.value = json::parse("{\"ok\":false,\"error\":\"busy\"}").value;
	CHECK(stays(rail.update(odd, kAllDebrid)));
	CHECK(rail.items() == all);
}

TEST(the_first_account_opens_its_library) {
	RailModel rail(Items{}, kTorBox);
	rail.update(status({}), kSettings);
	rail.touched();
	rail.account_added(kAllDebrid);
	// its item is there at once, also while the status is the one from before the sign-in
	CHECK_EQ(rail.index_of(kAllDebrid), 0);
	CHECK(stays(rail.update(status({}), kSettings)));
	CHECK_EQ(rail.index_of(kAllDebrid), 0);
	CHECK(goes_to(rail.update(status({kAllDebrid}, 2000), kSettings), kAllDebrid));
	CHECK(stays(rail.update(status({kAllDebrid}, 2000), kAllDebrid)));
	CHECK(stays(rail.update(status({kAllDebrid}, 3000), kSettings)));
}

TEST(the_first_account_does_not_pull_back_a_player_who_went_elsewhere) {
	RailModel rail(Items{}, kTorBox);
	rail.update(status({}), kSettings);
	rail.account_added(kTorBox);
	CHECK(stays(rail.update(status({}), kDownloads)));
	CHECK(stays(rail.update(status({kTorBox}, 2000), kDownloads)));
	CHECK(stays(rail.update(status({kTorBox}, 2000), kSettings)));
}

TEST(a_later_account_stays_in_accounts) {
	RailModel rail(Items{kTorBox}, kTorBox);
	rail.update(status({kTorBox}), kTorBox);
	rail.account_added(kAllDebrid);
	CHECK(rail.items() == (Items{kTorBox, kAllDebrid, kSearch, kDownloads, kInstall, kSettings}));
	CHECK(stays(rail.update(status({kTorBox}), kSettings)));
	CHECK(stays(rail.update(status({kTorBox, kAllDebrid}, 2000), kSettings)));
	CHECK_EQ(rail.services(), 2);
	// signing in again to one that was refused adds nothing
	rail.account_added(kTorBox);
	CHECK(stays(rail.update(status({kTorBox, kAllDebrid}, 3000), kSettings)));
	CHECK_EQ(rail.services(), 2);
}

TEST(an_added_account_the_service_does_not_know_goes_again) {
	RailModel rail(Items{kTorBox}, kTorBox);
	rail.update(status({kTorBox}), kTorBox);
	rail.account_added(kAllDebrid);
	// the first answer may have been on its way when the sign-in finished; the second was asked for after it
	rail.update(status({kTorBox}, 2000), kSettings);
	CHECK_EQ(rail.services(), 2);
	rail.update(status({kTorBox}, 3000), kSettings);
	CHECK_EQ(rail.services(), 1);
}

TEST(signing_out_removes_the_item) {
	RailModel rail(Items{kTorBox, kAllDebrid}, kTorBox);
	rail.update(status({kTorBox, kAllDebrid}), kTorBox);
	CHECK(stays(rail.update(status({kAllDebrid}, 2000), kSettings)));
	CHECK(rail.items() == (Items{kAllDebrid, kSearch, kDownloads, kInstall, kSettings}));
	CHECK(stays(rail.update(status({}, 3000), kSettings)));
	CHECK_EQ(rail.services(), 0);
}

TEST(a_service_that_disappears_while_open_gives_the_first_item) {
	RailModel rail(Items{kTorBox, kAllDebrid}, kAllDebrid);
	rail.update(status({kTorBox, kAllDebrid}), kAllDebrid);
	CHECK(goes_to(rail.update(status({kTorBox}, 2000), kAllDebrid), kTorBox));
	CHECK(goes_to(rail.update(status({}, 3000), kTorBox), kDownloads));
}

TEST(a_player_who_already_moved_is_not_moved) {
	RailModel rail(std::nullopt, kTorBox);
	rail.touched();
	CHECK(stays(rail.update(status({kTorBox}), kInstall)));
	RailModel none(std::nullopt, kTorBox);
	none.touched();
	CHECK(stays(none.update(status({}), kDownloads)));
	// but not left on a service that is not there
	RailModel gone(Items{kTorBox}, kTorBox);
	gone.touched();
	CHECK(gone.update(status({}), kTorBox).kind == Kind::Accounts);
	RailModel other(Items{kTorBox}, kTorBox);
	other.touched();
	CHECK(goes_to(other.update(status({kAllDebrid}), kTorBox), kAllDebrid));
}

// Without an account there is nowhere to add what a search finds
TEST(search_is_there_as_long_as_there_is_a_service) {
	RailModel rail(Items{}, kTorBox);
	rail.update(status({}), rail.first());
	CHECK_EQ(rail.index_of(kSearch), -1);
	rail.account_added(kAllDebrid);
	CHECK(rail.items() == (Items{kAllDebrid, kSearch, kDownloads, kInstall, kSettings}));
	CHECK_EQ(rail.services(), 1);
	CHECK(stays(rail.update(status({kAllDebrid}, 2000), kSearch)));
	// signed out of the last one while the search is open
	CHECK(goes_to(rail.update(status({}, 3000), kSearch), kDownloads));
	CHECK(rail.items() == (Items{kDownloads, kInstall, kSettings}));
}

TEST(up_and_down_go_through_the_visible_items) {
	RailModel rail(Items{kTorBox}, kTorBox);
	CHECK(rail.step(kTorBox, 1) == kSearch);
	CHECK(rail.step(kSearch, 1) == kDownloads);
	CHECK(rail.step(kDownloads, -1) == kSearch);
	CHECK(rail.step(kInstall, 1) == kSettings);
	CHECK(rail.step(kTorBox, -1) == kTorBox);
	CHECK(rail.step(kSettings, 1) == kSettings);
}

TEST_MAIN()
