// Settings > Accounts, without the GPU: what GET status says about each provider's account, in plain words
// (web: accountText, render's accounts list), and the date and drive wording the settings pages share.
#pragma once

#include "shell_model.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace dm {

// "2027-03-01" for a Unix time in seconds (UTC, as the web page's toISOString().slice(0, 10)); empty when not positive
std::string format_iso_date(int64_t unix_seconds);
// The first ten characters of an ISO time ("2027-03-01T00:00:00.000Z" gives "2027-03-01"); empty when it does not start
// like a date
std::string iso_date_of(const std::string &iso);

struct Account {
	SectionId section = SectionId::TorBox;
	std::string id;          // "torbox", "realdebrid", "premiumize", "alldebrid"
	std::string title;       // "TorBox", ...
	bool known = false;      // GET status has answered
	bool signed_in = false;
	bool refused = false;    // signed in, but the provider no longer accepts it: sign in again
	bool available = true;   // sign_in_available: false when this build has no client id for the provider
	std::string name;        // the account's name, empty when the service does not know it
	std::string plan;        // "Premium", "Free account", "Plan" ...; empty when not known
	std::string expiry;      // "2027-03-01", empty when none
	std::string note;        // what the user should know: "Downloads need a premium account", or the service's complaint
	// One line for the row: "Signed in as maya@example.org", "Not signed in", "Not available in this build"
	std::string headline;
	// A second line: "Premium until 2027-03-01 · Downloads need ...", empty when there is nothing to add
	std::string detail;
};

Account account_for(const Snapshot &snapshot, SectionId provider);
std::vector<Account> accounts_of(const Snapshot &snapshot);   // every provider, in rail order

// A provider's own words about signing in (web PROVIDERS[...].help)
std::string signin_help(SectionId provider);
// Where the code is entered when the service gave no address (web DEVICE_SITES)
std::string device_site(SectionId provider);
// The address as shown: no scheme and no "www."
std::string display_address(const std::string &url);

// ---------- the other settings pages' wording ----------

// "Internal storage" for /data..., "USB 1" for /mnt/usb1..., "Extended drive 1" for /mnt/ext1...; "Destination" for none
std::string drive_label(const std::string &path);
// "3 h 12 min", "12 min", "45 s", "2 d 4 h"
std::string format_uptime(int64_t seconds);

} // namespace dm
