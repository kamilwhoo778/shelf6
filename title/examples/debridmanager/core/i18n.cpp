#include "i18n.hpp"

#include <atomic>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace dm::i18n {

namespace {

std::atomic<Language> g_language{Language::English};

struct Pair {
	const char *en;
	const char *cs;
};

// English -> Czech. Neutral, polite console style ("Stáhnout", "Nastavení"); proper names stay as they are.
const Pair kCzech[] = {
	{"Move to top", "Přesunout na začátek"},
	{"Move up", "Posunout nahoru"},
	{"Move down", "Posunout dolů"},
	{"Watch list", "Sledované"},
	{"Watch", "Sledovat"},
	{"Unwatch", "Přestat sledovat"},
	{"Added to watch list", "Přidáno do sledovaných"},
	{"Removed from watch list", "Odebráno ze sledovaných"},
	{"Cannot add more titles", "Další hry nelze přidat"},
	{"Open Details and press Square to watch a game.", "V detailech hry stiskněte čtverec pro sledování."},
	{"System, English or Czech", "Podle systému, anglicky nebo česky"},
	{"Unpack ZIP, RAR and 7z", "Rozbalovat ZIP, RAR a 7z"},
	{"Unpack ZIP, RAR and 7z archives", "Rozbalovat archivy ZIP, RAR a 7z"},
	{"Automatically remove completed entries", "Automaticky odebírat dokončené položky"},
	{"Download destination", "Cíl stahování"},
	{"After downloading", "Po stažení"},
	{"Connections per file", "Připojení na soubor"},
	{"Performance", "Výkon"},
	{"Install automatically after download", "Po stažení automaticky nainstalovat"},
	{"Delete after successful installation", "Po úspěšné instalaci smazat"},
	{"Delete archives after successful unpacking", "Po úspěšném rozbalení smazat archivy"},
	{"Date format", "Formát data"},
	{"Still screens: no fog drift, no shimmer, no scan line and no springs that overshoot.", "Vypne pohyb mlhy, třpyt, skenovací čáru a pružné animace."},
	// rail and sections
	{"Library", "Knihovna"},
	{"Downloads", "Stahování"},
	{"Install", "Instalace"},
	{"Search", "Hledat"},
	{"Browse", "Procházet"},
	{"Settings", "Nastavení"},
	{"Accounts", "Účty"},
	{"Getting started", "Začínáme"},
	{"What's new", "Novinky"},
	// button bar
	{"Back", "Zpět"},
	{"Select", "Vybrat"},
	{"Open", "Otevřít"},
	{"Close", "Zavřít"},
	{"Cancel", "Zrušit"},
	{"OK", "OK"},
	{"Yes", "Ano"},
	{"No", "Ne"},
	{"Done", "Hotovo"},
	{"Retry", "Zkusit znovu"},
	{"Try again", "Zkusit znovu"},
	{"Delete", "Smazat"},
	{"Remove", "Odebrat"},
	{"Download", "Stáhnout"},
	{"Pause", "Pozastavit"},
	{"Resume", "Pokračovat"},
	{"Sort", "Řadit"},
	{"Filter", "Filtr"},
	{"Options", "Možnosti"},
	{"Details", "Podrobnosti"},
	{"Refresh", "Obnovit"},
	{"Continue", "Pokračovat"},
	{"Change", "Změnit"},
	{"Choose", "Zvolit"},
	{"Leave", "Ukončit"},
	{"Hold to leave", "Podržením ukončit"},
	{"Update", "Aktualizovat"},
	// sign-in
	{"Sign in", "Přihlásit se"},
	{"Sign out", "Odhlásit se"},
	{"Signed in", "Přihlášeno"},
	{"Not signed in", "Nepřihlášeno"},
	{"Enter this code", "Zadejte tento kód"},
	{"and enter this code", "a zadejte tento kód"},
	{"Waiting for sign-in", "Čeká se na přihlášení"},
	{"On your phone or computer, open", "V telefonu nebo počítači otevřete"},
	// downloads and installs
	{"Downloading", "Stahuje se"},
	{"Queued", "Ve frontě"},
	{"Paused", "Pozastaveno"},
	{"Finished", "Dokončeno"},
	{"Failed", "Selhalo"},
	{"Installing", "Instaluje se"},
	{"Installed", "Nainstalováno"},
	{"Extracting", "Rozbaluje se"},
	{"Waiting", "Čeká se"},
	{"Install now", "Instalovat"},
	{"Not enough space", "Nedostatek místa"},
	{"Free space", "Volné místo"},
	{"Download folder", "Složka pro stahování"},
	{"Nothing downloading", "Nic se nestahuje"},
	{"Nothing to install", "Nic k instalaci"},
	// library, search, browse
	{"Name", "Název"},
	{"Size", "Velikost"},
	{"Date", "Datum"},
	{"Newest first", "Nejnovější"},
	{"Oldest first", "Nejstarší"},
	{"Largest first", "Největší"},
	{"Smallest first", "Nejmenší"},
	{"A to Z", "A až Z"},
	{"Z to A", "Z až A"},
	{"Cached only", "Jen v mezipaměti"},
	{"No results", "Žádné výsledky"},
	{"Nothing here yet", "Zatím tu nic není"},
	{"Your library is empty", "Knihovna je prázdná"},
	{"Loading", "Načítání"},
	{"Loading…", "Načítání…"},
	{"Searching…", "Hledání…"},
	{"Files", "Soubory"},
	{"Folder", "Složka"},
	// settings
	{"Language / Jazyk", "Jazyk / Language"},
	{"Language", "Jazyk"},
	{"System language", "Jazyk systému"},
	{"Reduce motion", "Omezit pohyb"},
	{"On", "Zapnuto"},
	{"Off", "Vypnuto"},
	{"Version", "Verze"},
	{"About", "O aplikaci"},
	{"Check for updates", "Zkontrolovat aktualizace"},
	{"Up to date", "Aktuální"},
	{"Update available", "Je k dispozici aktualizace"},
	{"Service", "Služba"},
	// errors
	{"Error", "Chyba"},
	{"Something went wrong", "Něco se pokazilo"},
	{"The service is not running", "Služba neběží"},
	{"Cannot reach the service", "Službu nelze kontaktovat"},
	{"No connection", "Bez připojení"},
	{"Network error", "Chyba sítě"},
	{"timed out", "vypršel časový limit"},
	// common service messages shown as they come (src/ JSON "error" strings)
	{"not found", "nenalezeno"},
	{"unauthorized", "neautorizováno"},
	{"invalid token", "neplatný token"},
	{"not signed in", "nepřihlášeno"},
	{"not enough space", "nedostatek místa"},
	{"download failed", "stahování selhalo"},
	{"install failed", "instalace selhala"},
	{"rate limited", "příliš mnoho požadavků"},
};

const std::unordered_map<std::string_view, const char *> &table() {
	static const std::unordered_map<std::string_view, const char *> map = [] {
		std::unordered_map<std::string_view, const char *> m;
		for (const Pair &p : kCzech)
			m.emplace(p.en, p.cs);
		return m;
	}();
	return map;
}

} // namespace

Language from_system(int system_language) {
	return system_language == kSystemLangCzech ? Language::Czech : Language::English;
}

Language from_preference(const std::string &id, int system_language) {
	if (id == "cs")
		return Language::Czech;
	if (id == "en")
		return Language::English;
	return from_system(system_language);
}

const char *id(Language language) { return language == Language::Czech ? "cs" : "en"; }

const char *name(Language language) { return language == Language::Czech ? "Čeština" : "English"; }

void set_language(Language language) { g_language.store(language); }

Language language() { return g_language.load(); }

const char *tr(const char *english) {
	if (!english || language() != Language::Czech)
		return english;
	const auto &m = table();
	const auto it = m.find(std::string_view(english));
	return it == m.end() ? english : it->second;
}

std::string tr(const std::string &english) {
	if (language() != Language::Czech)
		return english;
	const auto &m = table();
	const auto it = m.find(std::string_view(english));
	return it == m.end() ? english : std::string(it->second);
}

int czech_form(long long n) {
	if (n < 0)
		n = -n;
	if (n == 1)
		return 0;
	if (n >= 2 && n <= 4)
		return 1;
	return 2;
}

const char *plural(long long n, const char *en_one, const char *en_other, const char *cs_one, const char *cs_few, const char *cs_many) {
	if (language() != Language::Czech)
		return (n == 1 || n == -1) ? en_one : en_other;
	switch (czech_form(n)) {
	case 0: return cs_one;
	case 1: return cs_few;
	default: return cs_many;
	}
}

std::string count(long long n, const char *en_one, const char *en_other, const char *cs_one, const char *cs_few, const char *cs_many) {
	return std::to_string(n) + " " + plural(n, en_one, en_other, cs_one, cs_few, cs_many);
}

} // namespace dm::i18n
