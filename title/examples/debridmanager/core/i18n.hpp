// The title's languages: English (the source text) and Czech.
//
// A call site keeps its English literal and wraps it: tr("Download"). With Czech active, tr returns the Czech text from the
// table in i18n.cpp; a string the table does not have (a new one, another worker's) falls back to the English it was given,
// so a missing translation is never an empty label. Counts use plural(): Czech has three forms (1, 2-4, 5 and more).
//
// Adding a string: wrap the English literal in tr(...) at the call site, and add {"English", "Czech"} to kCzech in i18n.cpp.
// For a count: plural(n, "file", "files", "soubor", "soubory", "souborů").
//
// The language comes from the preferences ("en", "cs", or "" to follow the console). The console's language is
// sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG = 1), where SCE_SYSTEM_PARAM_LANG_CZECH is 23; every other
// value is English.
#pragma once

#include <string>

namespace dm::i18n {

enum class Language { English, Czech };

inline constexpr int kSystemLangCzech = 23;   // SCE_SYSTEM_PARAM_LANG_CZECH

// The preference's stable ids: "" (follow the console), "en", "cs"
Language from_preference(const std::string &id, int system_language);
Language from_system(int system_language);
const char *id(Language language);
// The setting's label for a language, in that language: "English", "Čeština"
const char *name(Language language);

// Called by the title, not the standalone host tests.
inline void apply_preference(const std::string &preference, int system_language);
void set_language(Language language);
Language language();
inline void apply_preference(const std::string &preference, int system_language) {
	set_language(from_preference(preference, system_language));
}

// The text in the active language: the Czech one when Czech is active and the table has it, else `english`
const char *tr(const char *english);
std::string tr(const std::string &english);

// Czech plural form for n: 0 (one), 1 (two to four), 2 (five and more, and zero)
int czech_form(long long n);
// The word for n in the active language (English: one / other)
const char *plural(long long n, const char *en_one, const char *en_other, const char *cs_one, const char *cs_few, const char *cs_many);
// "3 soubory", "5 souborů", "1 file"
std::string count(long long n, const char *en_one, const char *en_other, const char *cs_one, const char *cs_few, const char *cs_many);

} // namespace dm::i18n

namespace dm {
using i18n::tr;
}
