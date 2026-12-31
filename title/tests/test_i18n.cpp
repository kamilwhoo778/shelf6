// The title's languages (core/i18n.hpp): English and Czech, the fallback to English, Czech plurals, the switch, and the
// language preference.
#include "check.hpp"
#include "i18n.hpp"
#include "preferences.hpp"

#include <string>

using namespace dm;

TEST(english_is_the_default_and_returns_the_text_given) {
	i18n::set_language(i18n::Language::English);
	CHECK_EQ(std::string(tr("Settings")), std::string("Settings"));
	CHECK_EQ(std::string(tr("A string nobody translated")), std::string("A string nobody translated"));
}

TEST(czech_translates_and_falls_back_to_english) {
	i18n::set_language(i18n::Language::Czech);
	CHECK_EQ(std::string(tr("Settings")), std::string("Nastavení"));
	CHECK_EQ(std::string(tr("Sign in")), std::string("Přihlásit se"));
	CHECK_EQ(tr(std::string("Download")), std::string("Stáhnout"));
	CHECK_EQ(std::string(tr("A string nobody translated")), std::string("A string nobody translated"));
	CHECK_EQ(std::string(tr("TorBox")), std::string("TorBox"));
	i18n::set_language(i18n::Language::English);
	CHECK_EQ(std::string(tr("Settings")), std::string("Settings"));
}

TEST(czech_plurals_have_three_forms) {
	CHECK_EQ(i18n::czech_form(1), 0);
	CHECK_EQ(i18n::czech_form(2), 1);
	CHECK_EQ(i18n::czech_form(4), 1);
	CHECK_EQ(i18n::czech_form(5), 2);
	CHECK_EQ(i18n::czech_form(0), 2);
	CHECK_EQ(i18n::czech_form(22), 2);
	i18n::set_language(i18n::Language::Czech);
	auto files = [](long long n) { return i18n::count(n, "file", "files", "soubor", "soubory", "souborů"); };
	CHECK_EQ(files(1), std::string("1 soubor"));
	CHECK_EQ(files(3), std::string("3 soubory"));
	CHECK_EQ(files(5), std::string("5 souborů"));
	i18n::set_language(i18n::Language::English);
	CHECK_EQ(files(1), std::string("1 file"));
	CHECK_EQ(files(3), std::string("3 files"));
}

TEST(the_preference_and_the_console_language_choose) {
	CHECK(i18n::from_preference("cs", 1) == i18n::Language::Czech);
	CHECK(i18n::from_preference("en", i18n::kSystemLangCzech) == i18n::Language::English);
	CHECK(i18n::from_preference("", i18n::kSystemLangCzech) == i18n::Language::Czech);
	CHECK(i18n::from_preference("", 1) == i18n::Language::English);
	CHECK(i18n::from_preference("", -1) == i18n::Language::English);
	CHECK_EQ(std::string(i18n::name(i18n::Language::Czech)), std::string("Čeština"));
}

TEST(the_language_is_kept_in_the_preferences) {
	Preferences p;
	CHECK(serialise_preferences(p).find("language") == std::string::npos);
	p.language = "cs";
	const PreferencesParse back = parse_preferences(serialise_preferences(p));
	CHECK(back.ok);
	CHECK_EQ(back.value.language, std::string("cs"));
	CHECK(back.value == p);
	CHECK_EQ(parse_preferences("{\"version\":1,\"language\":\"xx\"}").value.language, std::string());
}

TEST(watch_list_round_trip_and_bounds) {
	Preferences p;
	CHECK(p.toggle_watch("ps5:42"));
	CHECK(p.toggle_watch("ps4:42"));
	CHECK(p.toggle_watch("ps5:42"));
	CHECK(!p.watching("ps5:42"));
	CHECK(!p.toggle_watch(std::string(201,'x')));
	CHECK(parse_preferences(serialise_preferences(p)).value == p);
	CHECK(parse_preferences(R"({"version":1,"watch":["id",0,"id",""]})").value.watch.size() == 1);
}
TEST_MAIN()
