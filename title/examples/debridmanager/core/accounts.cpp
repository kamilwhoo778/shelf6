#include "accounts.hpp"

#include <cctype>
#include <cstdio>

namespace dm {

namespace {

// Days since 1970-01-01 to a civil date (Howard Hinnant's algorithm), UTC
void civil_from_days(int64_t z, int &year, int &month, int &day) {
	z += 719468;
	const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const int64_t doe = z - era * 146097;
	const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const int64_t y = yoe + era * 400;
	const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const int64_t mp = (5 * doy + 2) / 153;
	day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
	month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
	year = static_cast<int>(y + (month <= 2 ? 1 : 0));
}

bool looks_like_date(const std::string &s) {
	if (s.size() < 10)
		return false;
	for (int i = 0; i < 10; i++) {
		const bool dash = i == 4 || i == 7;
		if (dash ? s[static_cast<size_t>(i)] != '-' : !std::isdigit(static_cast<unsigned char>(s[static_cast<size_t>(i)])))
			return false;
	}
	return true;
}

std::string join(const std::string &a, const std::string &b) {
	if (a.empty())
		return b;
	if (b.empty())
		return a;
	return a + "  \xC2\xB7  " + b;
}

bool starts_with(const std::string &s, const char *prefix) { return s.compare(0, std::char_traits<char>::length(prefix), prefix) == 0; }

} // namespace

std::string format_iso_date(int64_t unix_seconds) {
	if (unix_seconds <= 0)
		return std::string();
	int y, m, d;
	civil_from_days(unix_seconds / 86400, y, m, d);
	char buf[16];
	std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", y, m, d);
	return buf;
}

std::string iso_date_of(const std::string &iso) { return looks_like_date(iso) ? iso.substr(0, 10) : std::string(); }

Account account_for(const Snapshot &snapshot, SectionId provider) {
	Account a;
	a.section = provider;
	const char *key = provider_id(provider);
	if (!key)
		return a;
	a.id = key;
	a.title = section_label(provider);
	const json::Value &p = snapshot.status.value["providers"][key];
	a.known = snapshot.status.has() && p.is_object();
	a.signed_in = a.known && p.flag("logged_in");
	a.available = !a.known || p.flag("sign_in_available", true);
	if (!a.known) {
		a.headline = "Checking...";
		return a;
	}
	if (!a.signed_in) {
		a.headline = a.available ? "Not signed in" : "Not available in this build";
		if (!a.available)
			a.detail = "This build has no sign-in for " + a.title + ".";
		return a;
	}
	a.refused = p.flag("refused");
	if (a.refused) {
		a.headline = "Sign in again";
		a.detail = a.title + " no longer accepts this console's sign-in.";
		return a;
	}
	const json::Value &u = p["user"];
	if (!u.is_object()) {
		a.headline = "Signed in";
		const std::string err = p.str("user_error");
		if (!err.empty())
			a.note = err;
		a.detail = a.note.empty() ? "Checking the account" : a.note;
		return a;
	}
	a.name = u.str("name");
	a.headline = a.name.empty() ? std::string("Signed in") : "Signed in as " + a.name;
	if (provider == SectionId::RealDebrid) {
		const std::string type = u.str("type");
		a.expiry = iso_date_of(u.str("expires"));
		if (type == "premium") {
			a.plan = "Premium";
		} else {
			a.plan = type.empty() ? "Free account" : (std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(type[0])))) + type.substr(1) + " account");
			a.note = "Downloads need a premium account";
			a.expiry.clear();
		}
	} else if (provider == SectionId::Premiumize || provider == SectionId::AllDebrid) {
		const int64_t until = u.integer("premium_until");
		if (u.flag("premium")) {
			a.plan = u.flag("trial") ? "Free trial" : "Premium";   // AllDebrid: a trial downloads too
			a.expiry = format_iso_date(until);
		} else {
			a.plan = "Free account";
			a.note = "Downloads need a premium account";
		}
	} else {
		a.plan = "Plan";
		a.expiry = iso_date_of(u.str("expires"));
	}
	std::string plan = a.plan;
	if (!a.expiry.empty())
		plan += " until " + a.expiry;
	else if (provider == SectionId::TorBox)
		plan.clear();
	a.detail = join(plan, a.note);
	return a;
}

std::vector<Account> accounts_of(const Snapshot &snapshot) {
	std::vector<Account> out;
	for (int i = 0; i < kSectionCount; i++) {
		const SectionId id = static_cast<SectionId>(i);
		if (is_provider(id))
			out.push_back(account_for(snapshot, id));
	}
	return out;
}

std::string signin_help(SectionId provider) {
	switch (provider) {
	case SectionId::TorBox:
		return "You get a code to enter on torbox.app, or a QR code to scan with your phone. Once you approve it there, TorBox gives this console its own key.";
	case SectionId::RealDebrid:
		return "You get a code to enter on real-debrid.com/device, or a QR code to scan with your phone. Once you approve it there, Real-Debrid gives this console its own token.";
	case SectionId::Premiumize:
		return "You get a code to enter on premiumize.me/device, or a QR code to scan with your phone. Once you approve it, Premiumize gives this console its own token.";
	case SectionId::AllDebrid:
		return "You get a code to enter on alldebrid.com/pin, or a QR code to scan with your phone. Once you approve it there, AllDebrid gives this console its own key.";
	default: return std::string();
	}
}

std::string device_site(SectionId provider) {
	switch (provider) {
	case SectionId::TorBox: return "torbox.app";
	case SectionId::RealDebrid: return "real-debrid.com/device";
	case SectionId::Premiumize: return "premiumize.me/device";
	case SectionId::AllDebrid: return "alldebrid.com/pin";
	default: return std::string();
	}
}

std::string display_address(const std::string &url) {
	std::string s = url;
	if (starts_with(s, "https://"))
		s.erase(0, 8);
	else if (starts_with(s, "http://"))
		s.erase(0, 7);
	if (starts_with(s, "www."))
		s.erase(0, 4);
	return s;
}

std::string drive_label(const std::string &path) {
	if (path.empty())
		return "Destination";
	for (const char *kind : {"usb", "ext"}) {
		const std::string prefix = std::string("/mnt/") + kind;
		if (path.compare(0, prefix.size(), prefix) == 0) {
			size_t n = prefix.size();
			std::string digits;
			while (n < path.size() && std::isdigit(static_cast<unsigned char>(path[n])))
				digits += path[n++];
			if (!digits.empty())
				return std::string(kind[0] == 'u' ? "USB " : "Extended drive ") + digits;
		}
	}
	return "Internal storage";
}

std::string format_uptime(int64_t seconds) {
	if (seconds < 0)
		seconds = 0;
	char buf[40];
	const long long d = seconds / 86400, h = (seconds % 86400) / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
	if (d > 0)
		std::snprintf(buf, sizeof buf, "%lld d %lld h", d, h);
	else if (h > 0)
		std::snprintf(buf, sizeof buf, "%lld h %lld min", h, m);
	else if (m > 0)
		std::snprintf(buf, sizeof buf, "%lld min", m);
	else
		std::snprintf(buf, sizeof buf, "%lld s", s);
	return buf;
}

} // namespace dm
