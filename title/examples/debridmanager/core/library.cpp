#include "library.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace dm::lib {

// ---------- providers and sources ----------

const char *provider_id(Provider p) {
	switch (p) {
	case Provider::TorBox: return "torbox";
	case Provider::RealDebrid: return "realdebrid";
	case Provider::Premiumize: return "premiumize";
	case Provider::AllDebrid: return "alldebrid";
	}
	return "";
}

const char *provider_title(Provider p) {
	switch (p) {
	case Provider::TorBox: return "TorBox";
	case Provider::RealDebrid: return "Real-Debrid";
	case Provider::Premiumize: return "Premiumize";
	case Provider::AllDebrid: return "AllDebrid";
	}
	return "";
}

SectionId section_of(Provider p) {
	switch (p) {
	case Provider::TorBox: return SectionId::TorBox;
	case Provider::RealDebrid: return SectionId::RealDebrid;
	case Provider::Premiumize: return SectionId::Premiumize;
	case Provider::AllDebrid: return SectionId::AllDebrid;
	}
	return SectionId::TorBox;
}

bool provider_of(SectionId id, Provider &out) {
	switch (id) {
	case SectionId::TorBox: out = Provider::TorBox; return true;
	case SectionId::RealDebrid: out = Provider::RealDebrid; return true;
	case SectionId::Premiumize: out = Provider::Premiumize; return true;
	case SectionId::AllDebrid: out = Provider::AllDebrid; return true;
	default: return false;
	}
}

const char *source_key(Source s) {
	switch (s) {
	case Source::Torrents: return "torrents";
	case Source::WebDownloads: return "webdl";
	case Source::Usenet: return "usenet";
	case Source::RdTorrents: return "rd-torrents";
	case Source::RdHistory: return "rd-history";
	case Source::PmCloud: return "pm-cloud";
	case Source::PmTransfers: return "pm-transfers";
	case Source::AdMagnets: return "ad-magnets";
	case Source::AdLinks: return "ad-links";
	}
	return "";
}

const char *source_label(Source s) {
	switch (s) {
	case Source::Torrents: return "Torrent";
	case Source::WebDownloads: return "Web";
	case Source::Usenet: return "Usenet";
	case Source::RdTorrents: return "Torrent";
	case Source::RdHistory: return "History";
	case Source::PmCloud: return "Cloud item";
	case Source::PmTransfers: return "Transfer";
	case Source::AdMagnets: return "Torrent";
	case Source::AdLinks: return "Saved link";
	}
	return "";
}

const char *source_name(Source s) {
	switch (s) {
	case Source::Torrents: return "torrents";
	case Source::WebDownloads: return "web downloads";
	case Source::Usenet: return "usenet";
	case Source::RdTorrents: return "torrents";
	case Source::RdHistory: return "history";
	case Source::PmCloud: return "cloud";
	case Source::PmTransfers: return "transfers";
	case Source::AdMagnets: return "torrents";
	case Source::AdLinks: return "saved links";
	}
	return "";
}

Provider source_provider(Source s) {
	switch (s) {
	case Source::Torrents:
	case Source::WebDownloads:
	case Source::Usenet: return Provider::TorBox;
	case Source::RdTorrents:
	case Source::RdHistory: return Provider::RealDebrid;
	case Source::PmCloud:
	case Source::PmTransfers: return Provider::Premiumize;
	case Source::AdMagnets:
	case Source::AdLinks: return Provider::AllDebrid;
	}
	return Provider::TorBox;
}

std::vector<Source> sources_of(Provider p) {
	switch (p) {
	case Provider::TorBox: return {Source::Torrents, Source::WebDownloads, Source::Usenet};
	case Provider::RealDebrid: return {Source::RdTorrents, Source::RdHistory};
	case Provider::Premiumize: return {Source::PmCloud, Source::PmTransfers};
	case Provider::AllDebrid: return {Source::AdMagnets, Source::AdLinks};
	}
	return {};
}

// ---------- text ----------

std::string dir_of(std::string_view path) {
	size_t start = 0;
	while (start < path.size() && path[start] == '/')
		start++;
	std::string_view n = path.substr(start);
	const size_t i = n.rfind('/');
	return i != std::string_view::npos && i > 0 ? std::string(n.substr(0, i)) : std::string();
}

std::string base_of(std::string_view path) {
	const size_t i = path.rfind('/');
	return std::string(i == std::string_view::npos ? path : path.substr(i + 1));
}

std::string lower(std::string_view text) {
	std::string out(text);
	for (char &c : out)
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	return out;
}

namespace {

bool ends_with_ci(std::string_view s, std::string_view suffix) {
	if (s.size() < suffix.size())
		return false;
	return lower(s.substr(s.size() - suffix.size())) == suffix;
}

bool contains_ci(std::string_view text, std::string_view part) { return lower(text).find(lower(part)) != std::string::npos; }

bool starts_with_ci(std::string_view s, std::string_view prefix) { return s.size() >= prefix.size() && lower(s.substr(0, prefix.size())) == prefix; }

bool is_digit(char c) { return c >= '0' && c <= '9'; }

std::string trim(std::string_view s) {
	size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r'))
		a++;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r'))
		b--;
	return std::string(s.substr(a, b - a));
}

} // namespace

bool is_disk_image(std::string_view name) {
	return ends_with_ci(name, ".ffpkg") || ends_with_ci(name, ".ffpfs") ||
	       ends_with_ci(name, ".ffpfsc") || ends_with_ci(name, ".exfat");
}

bool is_pkg(std::string_view name) { return ends_with_ci(name, ".pkg"); }

bool is_archive(std::string_view name) {
	// .zip, .rar, .rNN, .sNN
	if (ends_with_ci(name, ".zip") || ends_with_ci(name, ".rar"))
		return true;
	if (name.size() >= 4 && name[name.size() - 4] == '.') {
		const char c = static_cast<char>(name[name.size() - 3] | 0x20);
		if ((c == 'r' || c == 's') && is_digit(name[name.size() - 2]) && is_digit(name[name.size() - 1]))
			return true;
	}
	return false;
}

int natural_compare(std::string_view a, std::string_view b) {
	size_t i = 0, j = 0;
	while (i < a.size() && j < b.size()) {
		if (is_digit(a[i]) && is_digit(b[j])) {
			size_t ie = i, je = j;
			while (ie < a.size() && is_digit(a[ie]))
				ie++;
			while (je < b.size() && is_digit(b[je]))
				je++;
			size_t is = i, js = j;
			while (is + 1 < ie && a[is] == '0')
				is++;
			while (js + 1 < je && b[js] == '0')
				js++;
			const size_t la = ie - is, lb = je - js;
			if (la != lb)
				return la < lb ? -1 : 1;
			const int c = a.substr(is, la).compare(b.substr(js, lb));
			if (c != 0)
				return c < 0 ? -1 : 1;
			i = ie;
			j = je;
			continue;
		}
		const char x = static_cast<char>(a[i] >= 'A' && a[i] <= 'Z' ? a[i] - 'A' + 'a' : a[i]);
		const char y = static_cast<char>(b[j] >= 'A' && b[j] <= 'Z' ? b[j] - 'A' + 'a' : b[j]);
		if (x != y)
			return static_cast<unsigned char>(x) < static_cast<unsigned char>(y) ? -1 : 1;
		i++;
		j++;
	}
	if (i < a.size())
		return 1;
	if (j < b.size())
		return -1;
	return 0;
}

// ---------- numbers and dates ----------

int64_t number_of(const json::Value &v) {
	double d;
	if (v.is_number())
		d = v.as_double();
	else if (v.is_string()) {
		const std::string &s = v.as_string();
		if (s.empty())
			return kUnknown;
		char *end = nullptr;
		d = std::strtod(s.c_str(), &end);
		if (end == s.c_str() || *end != '\0')
			return kUnknown;
	} else
		return kUnknown;
	if (!std::isfinite(d) || d < 0 || d > 9.0e15)
		return kUnknown;
	return static_cast<int64_t>(d);
}

namespace {

// Days from 1970-01-01 to a civil date (Howard Hinnant's algorithm)
int64_t days_from_civil(int64_t y, int m, int d) {
	y -= m <= 2;
	const int64_t era = (y >= 0 ? y : y - 399) / 400;
	const int64_t yoe = y - era * 400;
	const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

void civil_from_days(int64_t z, int64_t &y, int &m, int &d) {
	z += 719468;
	const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const int64_t doe = z - era * 146097;
	const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = yoe + era * 400;
	const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const int64_t mp = (5 * doy + 2) / 153;
	d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
	m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
	y += m <= 2;
}

// Reads n digits at s[pos]; false when they are not there
bool digits(const std::string &s, size_t &pos, int n, int &out) {
	if (pos + static_cast<size_t>(n) > s.size())
		return false;
	int v = 0;
	for (int i = 0; i < n; i++) {
		if (!is_digit(s[pos + static_cast<size_t>(i)]))
			return false;
		v = v * 10 + (s[pos + static_cast<size_t>(i)] - '0');
	}
	pos += static_cast<size_t>(n);
	out = v;
	return true;
}

// ISO 8601 as the providers write it. A time without a zone is taken as UTC.
int64_t parse_iso(const std::string &s) {
	size_t pos = 0;
	int y, mo, d, h = 0, mi = 0, sec = 0;
	if (!digits(s, pos, 4, y) || pos >= s.size() || s[pos++] != '-' || !digits(s, pos, 2, mo) || pos >= s.size() || s[pos++] != '-' ||
	    !digits(s, pos, 2, d))
		return kUnknown;
	int64_t frac_ms = 0;
	int64_t offset_s = 0;
	if (pos < s.size()) {
		if (s[pos] != 'T' && s[pos] != ' ')
			return kUnknown;
		pos++;
		if (!digits(s, pos, 2, h) || pos >= s.size() || s[pos++] != ':' || !digits(s, pos, 2, mi))
			return kUnknown;
		if (pos < s.size() && s[pos] == ':') {
			pos++;
			if (!digits(s, pos, 2, sec))
				return kUnknown;
			if (pos < s.size() && s[pos] == '.') {
				pos++;
				int n = 0;
				int64_t v = 0;
				while (pos < s.size() && is_digit(s[pos])) {
					if (n < 3) {
						v = v * 10 + (s[pos] - '0');
						n++;
					}
					pos++;
				}
				while (n < 3) {
					v *= 10;
					n++;
				}
				frac_ms = v;
			}
		}
		if (pos < s.size()) {
			if (s[pos] == 'Z' || s[pos] == 'z')
				pos++;
			else if (s[pos] == '+' || s[pos] == '-') {
				const int sign = s[pos] == '-' ? -1 : 1;
				pos++;
				int oh, om = 0;
				if (!digits(s, pos, 2, oh))
					return kUnknown;
				if (pos < s.size() && s[pos] == ':')
					pos++;
				if (pos < s.size() && !digits(s, pos, 2, om))
					return kUnknown;
				offset_s = sign * (oh * 3600 + om * 60);
			}
			if (pos != s.size())
				return kUnknown;
		}
	}
	if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 24 || mi > 59 || sec > 60)
		return kUnknown;
	const int64_t seconds = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec - offset_s;
	const int64_t ms = seconds * 1000 + frac_ms;
	return ms > 0 ? ms : kUnknown;
}

} // namespace

int64_t instant_of(const json::Value &v) {
	if (v.is_number()) {
		const double d = v.as_double();
		return std::isfinite(d) && d > 0 && d < 8.64e12 ? static_cast<int64_t>(d * 1000.0) : kUnknown;
	}
	if (!v.is_string() || v.as_string().empty())
		return kUnknown;
	const std::string &s = v.as_string();
	bool numeric = true, dot = false;
	for (size_t i = 0; i < s.size(); i++) {
		if (is_digit(s[i]))
			continue;
		if (s[i] == '.' && !dot && i > 0 && i + 1 < s.size()) {
			dot = true;
			continue;
		}
		numeric = false;
		break;
	}
	if (numeric) {
		const double d = std::strtod(s.c_str(), nullptr);
		return d > 0 && d < 8.64e12 ? static_cast<int64_t>(d * 1000.0) : kUnknown;
	}
	return parse_iso(s);
}

std::string format_date(int64_t ms, bool month_first) {
	if (ms <= 0)
		return std::string();
	int64_t y;
	int m, d;
	civil_from_days(ms / 1000 / 86400, y, m, d);
	char buf[24];
	const int a = month_first ? m : d, b = month_first ? d : m;
	std::snprintf(buf, sizeof buf, "%02d/%02d/%02d", a, b, static_cast<int>(((y % 100) + 100) % 100));
	return buf;
}

// ---------- entries ----------

namespace {

std::string id_of(const json::Value &v) {
	if (v.is_string())
		return v.as_string();
	if (v.is_integer())
		return std::to_string(v.as_int());
	if (v.is_number())
		return v.dump();
	return std::string();
}

std::string first_text(const json::Value &raw, const char *a, const char *b) {
	const std::string x = raw.str(a);
	if (!x.empty())
		return x;
	return raw.str(b);
}

std::string strip_slashes(std::string s) {
	size_t i = 0;
	while (i < s.size() && s[i] == '/')
		i++;
	return s.substr(i);
}

void finish_key(Entry &e) { e.key = std::string(provider_id(e.provider)) + ":" + source_key(e.source) + ":" + e.id; }

Entry torbox_entry(Source source, const json::Value &raw) {
	Entry e;
	e.provider = Provider::TorBox;
	e.source = source;
	e.id = id_of(raw["id"]);
	e.name = first_text(raw, "name", "filename");
	if (e.name.empty())
		e.name = "(no name)";
	e.size = number_of(raw["size"]);
	e.added = instant_of(raw["created_at"]);
	const std::string ds = raw.str("download_state");
	e.ready = source == Source::WebDownloads ?
	          raw.flag("download_present") && !starts_with_ci(ds, "processing") && !starts_with_ci(ds, "downloading") :
	          raw.flag("download_present") || raw.flag("download_finished");
	if (e.ready) {
		e.state = State::Ready;
		const bool plain = starts_with_ci(ds, "completed") || starts_with_ci(ds, "cached") || starts_with_ci(ds, "uploading") ||
		                   starts_with_ci(ds, "seeding");
		e.state_text = !ds.empty() && !plain ? ds : "ready";
	} else if (contains_ci(ds, "error") || contains_ci(ds, "fail") || contains_ci(ds, "stalled") || contains_ci(ds, "dead")) {
		e.state = State::Failed;
		e.state_text = ds;
	} else {
		e.state = State::Busy;
		std::string pct;
		if (raw["progress"].is_number())
			pct = " " + std::to_string(static_cast<int>(std::lround(raw["progress"].as_double() * 100.0))) + "%";
		e.state_text = (ds.empty() ? "processing" : ds) + pct;
	}
	e.has_files = raw["files"].is_array();
	for (const json::Value &f : raw["files"].items()) {
		FileEntry file;
		file.id = id_of(f["id"]);
		file.path = f.str("name");
		const std::string shortn = f.str("short_name");
		file.label = shortn.empty() ? file.path : shortn;
		file.job_name = shortn.empty() ? base_of(file.path) : shortn;
		file.size = number_of(f["size"]);
		e.files.push_back(std::move(file));
	}
	finish_key(e);
	return e;
}

// The files of a torrent with their links, as rd/info, ad/magnets and ad/files give them
std::vector<FileEntry> linked_files(const json::Value &files) {
	std::vector<FileEntry> out;
	for (const json::Value &f : files.items()) {
		FileEntry file;
		file.id = id_of(f["id"]);
		file.path = strip_slashes(f.str("path"));
		file.label = file.path;
		file.job_name = base_of(file.path);
		file.size = number_of(f["bytes"]);
		file.link = f.str("link");
		out.push_back(std::move(file));
	}
	return out;
}

// A torrent of Real-Debrid or AllDebrid: the service gives both in the same words
Entry debrid_torrent_entry(Source source, const json::Value &raw) {
	Entry e;
	e.provider = source_provider(source);
	e.source = source;
	e.id = id_of(raw["id"]);
	e.name = first_text(raw, "name", "filename");
	if (e.name.empty())
		e.name = "(no name)";
	e.size = number_of(raw["bytes"]);
	e.added = instant_of(raw["added"]);
	const std::string status = raw.str("status");
	e.ready = status == "downloaded";
	if (e.ready) {
		e.state = State::Ready;
		e.state_text = "ready";
	} else {
		e.state = status.find("error") != std::string::npos || status.find("virus") != std::string::npos || status.find("dead") != std::string::npos
		              ? State::Failed
		              : State::Busy;
		e.state_text = status + (status == "downloading" ? " " + std::to_string(raw.integer("progress")) + "%" : "");
	}
	for (const json::Value &l : raw["links"].items())
		if (l.is_string())
			e.links.push_back(l.as_string());
	e.has_files = raw["files"].is_array();   // AllDebrid: the files are in the list, except for a torrent it gave none for
	e.files = linked_files(raw["files"]);
	finish_key(e);
	return e;
}

// One link that is one file: Real-Debrid's history, AllDebrid's saved links
Entry debrid_link_entry(Source source, const json::Value &raw) {
	Entry e;
	e.provider = source_provider(source);
	e.source = source;
	e.id = id_of(raw["id"]);
	e.name = first_text(raw, "name", "filename");
	if (e.name.empty())
		e.name = "(no name)";
	e.size = number_of(raw[source == Source::RdHistory ? "filesize" : "bytes"]);
	e.added = instant_of(raw[source == Source::RdHistory ? "generated" : "added"]);
	e.link = raw.str("link");
	e.host = raw.str("host");
	e.ready = !e.link.empty();
	e.state = State::Ready;
	finish_key(e);
	return e;
}

Entry pm_cloud_entry(const json::Value &raw, bool folder) {
	Entry e;
	e.provider = Provider::Premiumize;
	e.source = Source::PmCloud;
	e.id = id_of(raw["id"]);
	e.name = first_text(raw, "name", "filename");
	if (e.name.empty())
		e.name = "(no name)";
	e.group = folder;
	e.size = folder ? kUnknown : number_of(raw["size"]);
	e.added = instant_of(raw["created_at"]);
	e.target = e.id;
	e.ready = true;
	e.state = State::Ready;
	e.state_text = "Ready";
	finish_key(e);
	return e;
}

Entry pm_transfer_entry(const json::Value &raw) {
	Entry e;
	e.provider = Provider::Premiumize;
	e.source = Source::PmTransfers;
	e.id = id_of(raw["id"]);
	e.name = first_text(raw, "name", "filename");
	if (e.name.empty())
		e.name = "(no name)";
	e.added = instant_of(raw["created_at"]);
	const std::string status = raw.str("status");
	const std::string file_id = id_of(raw["file_id"]), folder_id = id_of(raw["folder_id"]);
	e.target = !file_id.empty() ? file_id : folder_id;
	e.group = file_id.empty() && !folder_id.empty();
	e.message = raw.str("message");
	const bool finished = status == "finished" || status == "seeding";
	e.ready = finished && !e.target.empty();
	const bool bad = status == "error";
	if (bad) {
		e.state = State::Failed;
		e.state_text = "Failed";
	} else if (finished) {
		e.state = State::Ready;
		e.state_text = "Ready";
	} else {
		e.state = State::Busy;
		std::string pct;
		if (raw["progress"].is_number())
			pct = " " + std::to_string(static_cast<int>(std::floor(raw["progress"].as_double() * 100.0))) + "%";
		e.state_text = (status == "running" ? "Processing" : status.empty() ? "Queued" : status) + pct;
	}
	finish_key(e);
	return e;
}

} // namespace

std::vector<Entry> parse_rows(Source source, const json::Value &reply) {
	std::vector<Entry> out;
	switch (source) {
	case Source::Torrents:
	case Source::WebDownloads:
	case Source::Usenet: {
		const json::Value &data = reply["data"];
		if (data.is_array()) {
			for (const json::Value &row : data.items())
				out.push_back(torbox_entry(source, row));
		} else if (data.is_object())
			out.push_back(torbox_entry(source, data));
		break;
	}
	case Source::RdTorrents:
	case Source::AdMagnets:
		for (const json::Value &row : reply["data"].items())
			out.push_back(debrid_torrent_entry(source, row));
		break;
	case Source::RdHistory:
	case Source::AdLinks:
		for (const json::Value &row : reply["data"].items())
			out.push_back(debrid_link_entry(source, row));
		break;
	case Source::PmCloud:
		for (const json::Value &row : reply["folders"].items())
			out.push_back(pm_cloud_entry(row, true));
		for (const json::Value &row : reply["files"].items())
			out.push_back(pm_cloud_entry(row, false));
		break;
	case Source::PmTransfers:
		for (const json::Value &row : reply["transfers"].items())
			out.push_back(pm_transfer_entry(row));
		break;
	}
	return out;
}

int64_t reply_total(const json::Value &reply) {
	const json::Value &t = reply["total"];
	return t.is_number() && t.as_double() >= 0 ? t.as_int() : kUnknown;
}

bool library_ready(const Entry &e) {
	switch (e.source) {
	case Source::Torrents:
	case Source::WebDownloads:
	case Source::Usenet: return e.ready && !e.files.empty();
	// The list may omit the links. Opening this ID always asks torrents/info for the files.
	case Source::RdTorrents: return e.ready && !e.id.empty();
	case Source::RdHistory:
	case Source::AdLinks: return !e.link.empty();
	case Source::AdMagnets: return e.ready && (!e.has_files || !e.files.empty());   // files not known yet are read when it is opened
	case Source::PmTransfers: return e.ready;
	case Source::PmCloud: return true;
	}
	return false;
}

std::optional<Entry> ready_transfer(Provider provider, const json::Value &info) {
	if (provider != Provider::RealDebrid && provider != Provider::AllDebrid) return {};
	const bool rd = provider == Provider::RealDebrid;
	auto entry = debrid_torrent_entry(rd ? Source::RdTorrents : Source::AdMagnets, info);
	if (!entry.ready || entry.id.empty()) return {};
	if (rd && !info.flag("paired")) {
		if (entry.links.empty() || std::any_of(entry.links.begin(), entry.links.end(), [](const auto &s) { return s.empty(); })) return {};
	} else {
		if (entry.files.empty()) return {};
		for (const auto &file : entry.files) {
			if (file.link.empty() || file.path.empty()) return {};
			if (rd) entry.links.push_back(file.link);
		}
	}
	return entry;
}

Capabilities capabilities(const Entry &e) {
	Capabilities c;
	if (e.hosted) {
		c.multiple = e.files.size() > 1;
		c.single_pkg = e.files.size() == 1 && is_pkg(e.files[0].path);
		return c;
	}
	switch (e.source) {
	case Source::Torrents:
	case Source::WebDownloads:
	case Source::Usenet:
		c.multiple = e.files.size() > 1;
		c.zip = e.files.size() > 1;
		c.single_pkg = e.files.size() == 1 && is_pkg(e.files[0].path);
		break;
	case Source::RdTorrents:
		c.multiple = e.links.size() != 1;
		c.single_pkg = e.links.size() == 1 && is_pkg(e.name);
		break;
	case Source::RdHistory:
	case Source::AdLinks: c.single_pkg = !e.link.empty() && is_pkg(e.name); break;
	case Source::AdMagnets:
		c.multiple = !e.has_files || e.files.size() > 1;
		c.single_pkg = e.has_files && e.files.size() == 1 && is_pkg(e.files[0].path);
		break;
	case Source::PmCloud:
	case Source::PmTransfers:
		c.multiple = e.group;
		c.single_pkg = !e.group && is_pkg(e.name);
		break;
	}
	return c;
}

// ---------- sorting and search ----------

const char *sort_label(Sort s) {
	switch (s) {
	case Sort::NameAsc: return "Name A to Z";
	case Sort::NameDesc: return "Name Z to A";
	case Sort::SizeDesc: return "Largest first";
	case Sort::SizeAsc: return "Smallest first";
	case Sort::DateDesc: return "Newest first";
	case Sort::DateAsc: return "Oldest first";
	}
	return "";
}

namespace {

int compare(const Entry &a, const Entry &b, Sort sort) {
	const bool desc = sort == Sort::NameDesc || sort == Sort::SizeDesc || sort == Sort::DateDesc;
	int n;
	if (sort == Sort::NameAsc || sort == Sort::NameDesc)
		n = natural_compare(a.name, b.name);
	else {
		const bool size = sort == Sort::SizeAsc || sort == Sort::SizeDesc;
		const int64_t x = size ? a.size : a.added, y = size ? b.size : b.added;
		if (x == kUnknown || y == kUnknown) {
			if (x == kUnknown && y != kUnknown)
				return 1; // unknown last, in either direction
			if (y == kUnknown && x != kUnknown)
				return -1;
			n = 0;
		} else
			n = x < y ? -1 : x > y ? 1 : 0;
	}
	if (desc)
		n = -n;
	if (n != 0)
		return n;
	return a.key.compare(b.key);
}

} // namespace

bool before(const Entry &a, const Entry &b, Sort sort) { return compare(a, b, sort) < 0; }

void sort_entries(std::vector<const Entry *> &entries, Sort sort) {
	std::stable_sort(entries.begin(), entries.end(), [sort](const Entry *a, const Entry *b) { return before(*a, *b, sort); });
}

bool matches(const Entry &e, std::string_view query) {
	if (query.empty())
		return true;
	const std::string q = lower(trim(query));
	if (q.empty() || lower(e.name).find(q) != std::string::npos)
		return true;
	for (const FileEntry &f : e.files)
		if (lower(f.path).find(q) != std::string::npos || lower(f.label).find(q) != std::string::npos)
			return true;
	return false;
}

// ---------- quick filters ----------

const char *quick_label(Quick q) {
	switch (q) {
	case Quick::Ps4: return "PS4";
	case Quick::Ps5: return "PS5";
	case Quick::Fpkg: return "FPKG";
	case Quick::Pkg: return "PKG";
	case Quick::Ppsa: return "PPSA";
	}
	return "";
}

namespace {

bool alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool starts(std::string_view t, size_t at, std::string_view word) {
	if (at + word.size() > t.size())
		return false;
	for (size_t i = 0; i < word.size(); i++) {
		char c = t[at + i];
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
		if (c != word[i])
			return false;
	}
	return true;
}
// (^|[^a-z0-9])(word|prefix\d{5}) ; with `exact`, the five digits must not be followed by another (?!\d)
bool platform(std::string_view t, std::string_view word, std::string_view prefix, bool exact) {
	for (size_t i = 0; i < t.size(); i++) {
		if (i > 0 && alnum(t[i - 1]))
			continue;
		if (!word.empty() && starts(t, i, word))
			return true;
		if (starts(t, i, prefix)) {
			size_t j = i + prefix.size();
			size_t n = 0;
			while (j + n < t.size() && n < 5 && digit(t[j + n]))
				n++;
			if (n == 5 && (!exact || j + 5 >= t.size() || !digit(t[j + 5])))
				return true;
		}
	}
	return false;
}
// \.pkg([^a-z0-9]|$) or \.ffpkg([^a-z0-9]|$)
bool dot_pkg(std::string_view t, bool ffpkg) {
	for (size_t i = 0; i < t.size(); i++) {
		if (t[i] != '.')
			continue;
		for (std::string_view ext : {std::string_view("pkg"), std::string_view("ffpkg")}) {
			if (ext == "ffpkg" && !ffpkg)
				continue;
			if (starts(t, i + 1, ext)) {
				const size_t end = i + 1 + ext.size();
				if (end >= t.size() || !alnum(t[end]))
					return true;
			}
		}
	}
	return false;
}

} // namespace

std::string quick_text(const Entry &e) {
	std::string text = e.name;
	for (const FileEntry &f : e.files) {
		const std::string &n = f.path.empty() ? f.label : f.path;
		if (!n.empty())
			text += "\n" + n;
	}
	return text;
}

bool quick_pattern(Quick q, std::string_view text) {
	switch (q) {
	case Quick::Ps4: return platform(text, "ps4", "cusa", false);
	case Quick::Ps5: return platform(text, "ps5", "ppsa", false);
	case Quick::Fpkg: {
		for (size_t i = 0; i < text.size(); i++)
			if (starts(text, i, "fpkg"))
				return true;
		return dot_pkg(text, true);
	}
	case Quick::Pkg: return dot_pkg(text, false);
	case Quick::Ppsa: return platform(text, "", "ppsa", true);
	}
	return false;
}

bool quick_matches(std::string_view text, const QuickSet &on) {
	if (on.has(Quick::Ps4) || on.has(Quick::Ps5)) {
		const bool either = (on.has(Quick::Ps4) && quick_pattern(Quick::Ps4, text)) || (on.has(Quick::Ps5) && quick_pattern(Quick::Ps5, text));
		if (!either)
			return false;
	}
	for (Quick q : {Quick::Fpkg, Quick::Pkg, Quick::Ppsa})
		if (on.has(q) && !quick_pattern(q, text))
			return false;
	return true;
}

bool matches(const Entry &e, std::string_view query, const QuickSet &on) {
	return matches(e, query) && (!on.any() || quick_matches(quick_text(e), on));
}

// ---------- paging ----------

namespace {

// Lists asked for by page number, with the total in every answer; the others go by offset, or come in one piece
bool by_page_number(Source s) { return s == Source::RdTorrents || s == Source::RdHistory || s == Source::AdMagnets || s == Source::AdLinks; }

} // namespace

bool SourceList::wants(bool fresh, bool more) const {
	if (loading && !fresh)
		return false;
	if (started && !fresh && !more)
		return false;
	if (more && started && complete)
		return false;
	return true;
}

std::optional<Request> SourceList::begin(bool fresh, bool more) {
	if (!wants(fresh, more))
		return std::nullopt;
	if (fresh)
		size_ = page_size(source);   // a fresh load asks for the full page again: what was too large may have shrunk
	more_ = more && started && !fresh && !restart_;
	if (!more_) {
		pages = 0;   // a fresh load starts the count and the bound again
		capped = false;
		complete = false;
		offset_ = 0;
	}
	started = true;
	at_ = more_ ? offset_ : 0;
	fresh_ = fresh;
	retrying_ = false;
	loading = true;
	error.clear();
	version++;
	return make_request();
}

Request SourceList::make_request() const {
	switch (source) {
	case Source::PmCloud: return api::pm_folder();
	case Source::PmTransfers: return api::pm_transfers();
	// Real-Debrid counts pages of the size asked for: the page that holds the row `at_` (a page of another size than the
	// ones before it starts a little before it; the entries it repeats are the same entries)
	case Source::RdTorrents: return api::rd_torrents(static_cast<int>(at_ / size_) + 1, size_);
	case Source::RdHistory: return api::rd_downloads(static_cast<int>(at_ / size_) + 1, size_);
	case Source::AdMagnets: return api::ad_magnets(static_cast<int>(at_ / size_) + 1, size_);
	case Source::AdLinks: return api::ad_links(static_cast<int>(at_ / size_) + 1, size_);
	default: return api::list(source_key(source), size_, static_cast<int>(at_), fresh_ || bypass_cache);
	}
}

std::optional<Request> SourceList::retry() {
	if (!retrying_)
		return std::nullopt;
	retrying_ = false;
	loading = true;
	version++;   // the answer of the request that was too large is spent; only this one counts
	return make_request();
}

bool SourceList::finish(uint32_t v, const Reply &reply) {
	if (v != version)
		return false;
	if (!reply.ok && reply.too_large && source != Source::PmCloud && source != Source::PmTransfers && size_ > kMinPage) {
		size_ = std::max(kMinPage, size_ / 2);   // asked for again at half the size, from the same place
		retrying_ = true;                        // still loading: the hub sends retry()'s request
		return true;
	}
	loading = false;
	if (!reply.ok) {
		error = reply.error;
		complete = false;
		if (!more_)
			restart_ = true;
		return true;
	}
	restart_ = false;
	std::vector<Entry> rows = parse_rows(source, reply.json);
	const size_t raw = rows.size();
	if (!more_) {
		items.clear();
		index_.clear();
	}
	const size_t previous = items.size();
	// web: [...new Map(combined.map(x => [x._key, x])).values()]: the first place of a key, its last value
	for (Entry &e : rows) {
		auto it = index_.find(e.key);
		if (it == index_.end()) {
			index_.emplace(e.key, items.size());
			items.push_back(std::move(e));
		} else
			items[it->second] = std::move(e);
	}
	pages++;
	const size_t full = static_cast<size_t>(size_);   // what this page asked for: a page short of it is the last
	const bool numbered = by_page_number(source);
	page = numbered ? static_cast<int>(at_ / full) + 1 : pages;
	offset_ = numbered ? (at_ / full + 1) * full : at_ + raw;
	total = reply_total(reply.json);
	loaded = true;
	switch (source) {
	case Source::PmCloud:
	case Source::PmTransfers: complete = true; break;
	case Source::RdTorrents:
	case Source::RdHistory:
	case Source::AdMagnets:
	case Source::AdLinks:
		complete = total == kUnknown && raw < full;
		if (total != kUnknown) {
			complete = static_cast<int64_t>(items.size()) >= total;
			if (raw == 0 && !complete) {
				complete = true;
				error = "The service ended before its reported total; coverage is incomplete. Refresh to retry.";
			}
		}
		break;
	default: complete = raw < full; break;
	}
	if (more_ && raw > 0 && items.size() == previous) {
		complete = true;
		error = "The service repeated a page; coverage is incomplete. Refresh to retry.";
	}
	return true;
}

// ---------- keeping a loaded list current ----------

bool newest_first(Source s) {
	switch (s) {
	case Source::Torrents:
	case Source::WebDownloads:
	case Source::Usenet:
	case Source::RdTorrents:
	case Source::RdHistory:
	case Source::AdMagnets:
	case Source::AdLinks: return true;
	case Source::PmCloud:
	case Source::PmTransfers: return false;
	}
	return false;
}

std::string updated_text(int64_t age_ms) {
	if (age_ms < 0)
		return std::string();
	const int64_t minutes = age_ms / 60000;
	if (minutes < 1)
		return "Updated just now";
	if (minutes < 60)
		return "Updated " + std::to_string(minutes) + " min ago";
	const int64_t hours = minutes / 60;
	return "Updated " + std::to_string(hours) + (hours == 1 ? " hour ago" : " hours ago");
}

namespace {

// Does a refreshed row differ from the one held? Every field the screens show or act on (the key is the same by construction).
bool same_files(const std::vector<FileEntry> &a, const std::vector<FileEntry> &b) {
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); i++)
		if (a[i].id != b[i].id || a[i].path != b[i].path || a[i].label != b[i].label || a[i].job_name != b[i].job_name || a[i].size != b[i].size ||
		    a[i].link != b[i].link)
			return false;
	return true;
}

bool same_entry(const Entry &a, const Entry &b) {
	if (a.name != b.name || a.added != b.added || a.state != b.state || a.state_text != b.state_text || a.ready != b.ready || a.message != b.message ||
	    a.host != b.host || a.links != b.links || a.link != b.link || a.group != b.group || a.target != b.target)
		return false;
	// A Premiumize group's size and files are not in the list: the hub reads them from the group's folders and puts them on the entry
	if (a.group)
		return true;
	return a.size == b.size && a.has_files == b.has_files && same_files(a.files, b.files);
}

// What "N new" counts: an entry the library lists. A Premiumize transfer is the same thing as the cloud entry it ends in, so it is not counted
// twice, and a Real-Debrid download or an AllDebrid saved link is one the user made themselves (their own action, not news).
bool counts_as_new(const Entry &e) {
	return e.source != Source::PmTransfers && e.source != Source::RdHistory && e.source != Source::AdLinks && library_ready(e);
}

} // namespace

bool SourceList::ordered_newest_first() const {
	size_t pairs = 0, bad = 0;
	int64_t previous = kUnknown;
	for (const Entry &e : items) {
		if (e.added == kUnknown)
			continue;
		if (previous != kUnknown) {
			pairs++;
			if (e.added > previous)
				bad++;
		}
		previous = e.added;
	}
	if (pairs < kOrderSample)
		return newest_first(source);   // too few dates to tell: a short list is one page anyway, and read whole costs the same
	return newest_first(source) && bad * 50 <= pairs;   // a few rows out of place do not matter (at most one pair in fifty)
}

Request SourceList::light_request(bool second) const {
	const size_t at = second ? light_next_ : 0;
	const int size = light_size_;
	switch (source) {
	case Source::RdTorrents: return api::rd_torrents(static_cast<int>(at / static_cast<size_t>(size)) + 1, size);
	case Source::RdHistory: return api::rd_downloads(static_cast<int>(at / static_cast<size_t>(size)) + 1, size);
	case Source::AdMagnets: return api::ad_magnets(static_cast<int>(at / static_cast<size_t>(size)) + 1, size);
	case Source::AdLinks: return api::ad_links(static_cast<int>(at / static_cast<size_t>(size)) + 1, size);
	default: return api::list(source_key(source), size, static_cast<int>(at), true);   // the service's cache is bypassed: a light refresh asks the provider
	}
}

std::optional<Request> SourceList::light_begin(bool second) {
	if (!loaded || loading || !newest_first(source) || (second && light_size_ <= 0))
		return std::nullopt;
	if (!second)
		light_size_ = size_;   // the size the first load settled on: a page of big packs may have been too large at the full size
	return light_request(second);
}

LightStep SourceList::light_finish(const Reply &reply, bool second, Refreshed &out) {
	if (!reply.ok) {
		if (reply.too_large && light_size_ > kMinPage) {
			light_size_ = std::max(kMinPage, light_size_ / 2);   // the same page again, smaller
			return LightStep::Again;
		}
		return LightStep::Failed;
	}
	std::vector<Entry> rows = parse_rows(source, reply.json);
	out.rows = rows.size();
	out.full_page = rows.size() >= static_cast<size_t>(light_size_);
	if (!second)
		light_next_ = static_cast<size_t>(light_size_);
	std::vector<Entry> fresh;
	std::unordered_map<std::string, size_t> fresh_at;
	size_t held = 0;
	for (Entry &e : rows) {
		auto it = index_.find(e.key);
		if (it != index_.end()) {
			held++;
			Entry &was = items[it->second];
			if (!same_entry(was, e)) {
				out.changed++;
				out.changed_ids.push_back(e.id);
				if (!library_ready(was) && counts_as_new(e))
					out.news++;
				was = std::move(e);
			}
			continue;
		}
		auto again = fresh_at.find(e.key);
		if (again != fresh_at.end()) {
			fresh[again->second] = std::move(e);   // a key twice in one page: the last value, in the first place
			continue;
		}
		fresh_at.emplace(e.key, fresh.size());
		fresh.push_back(std::move(e));
	}
	out.added = fresh.size();
	out.all_new = held == 0 && !fresh.empty();
	for (const Entry &e : fresh)
		if (counts_as_new(e))
			out.news++;
	if (!fresh.empty()) {
		// the new ones lead, in the order the provider gave them; every place after them moves up by as many
		const size_t n = fresh.size();
		for (auto &place : index_)
			place.second += n;
		items.insert(items.begin(), std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
		for (size_t i = 0; i < n; i++)
			index_[items[i].key] = i;
	}
	const int64_t reported = reply_total(reply.json);
	if (reported != kUnknown)
		total = reported;
	return LightStep::Merged;
}

Refreshed SourceList::adopt(SourceList &&fresh) {
	Refreshed out;
	for (const Entry &e : fresh.items) {
		auto it = index_.find(e.key);
		if (it == index_.end()) {
			out.added++;
			if (counts_as_new(e))
				out.news++;
			continue;
		}
		const Entry &was = items[it->second];
		if (!same_entry(was, e)) {
			out.changed++;
			out.changed_ids.push_back(e.id);
			if (!library_ready(was) && counts_as_new(e))
				out.news++;
		}
	}
	out.removed = items.size() - (fresh.items.size() - out.added);   // what is held and was not seen again (neither list repeats a key)
	if (!out.different())
		return out;
	items = std::move(fresh.items);
	index_ = std::move(fresh.index_);
	total = fresh.total;
	complete = fresh.complete;
	capped = fresh.capped;
	page = fresh.page;
	pages = fresh.pages;
	offset_ = fresh.offset_;
	error.clear();
	version++;   // an answer that was on its way for the old list is of no use
	return out;
}

// ---------- Premiumize groups ----------

GroupCollector::GroupCollector(std::string root) : GroupCollector(std::move(root), Limits()) {}

GroupCollector::GroupCollector(std::string root, Limits limits) : limits_(limits) { pending_.push_back({std::move(root), std::string()}); }

namespace {
bool contains(const std::vector<std::string> &v, const std::string &s) { return std::find(v.begin(), v.end(), s) != v.end(); }
} // namespace

bool GroupCollector::next(std::string &folder_id) {
	if (state_ != State::Working || reading_)
		return false;
	if (pending_.empty()) {
		finish();
		return false;
	}
	current_ = pending_.back();
	pending_.pop_back();
	if (contains(seen_, current_.id)) {
		fail("The service repeated a file group; its full contents could not be loaded.");
		return false;
	}
	if (seen_.size() >= limits_.max_folders) {
		fail("This item's file list is too large to load completely.");
		return false;
	}
	seen_.push_back(current_.id);
	reading_ = true;
	folder_id = current_.id;
	return true;
}

void GroupCollector::accept(const json::Value &reply) {
	if (!reading_ || state_ != State::Working)
		return;
	reading_ = false;
	for (const json::Value &f : reply["files"].items()) {
		const std::string id = id_of(f["id"]);
		if (contains(file_ids_, id))
			continue;
		if (file_ids_.size() >= limits_.max_files) {
			fail("This item's file list is too large to load completely.");
			return;
		}
		file_ids_.push_back(id);
		FileEntry file;
		file.id = id;
		const std::string name = f.str("name");
		file.path = current_.prefix + name;
		file.label = file.path;
		file.job_name = name;
		file.size = number_of(f["size"]);
		files_.push_back(std::move(file));
	}
	const std::vector<json::Value> &folders = reply["folders"].items();
	for (auto it = folders.rbegin(); it != folders.rend(); ++it)
		pending_.push_back({id_of((*it)["id"]), current_.prefix + it->str("name") + "/"});
	if (pending_.empty())
		finish();
}

void GroupCollector::fail(const std::string &message) {
	state_ = State::Failed;
	error_ = message;
	reading_ = false;
}

void GroupCollector::finish() {
	std::stable_sort(files_.begin(), files_.end(), [](const FileEntry &a, const FileEntry &b) {
		const int c = natural_compare(a.path, b.path);
		return c != 0 ? c < 0 : a.path < b.path;
	});
	info_.files = files_;
	info_.count = static_cast<int>(files_.size());
	int64_t total = 0;
	for (const FileEntry &f : files_) {
		if (f.size == kUnknown) {
			total = kUnknown;
			break;
		}
		total += f.size;
	}
	info_.total = total;
	info_.container_ids = seen_;
	state_ = State::Done;
}

std::vector<const Entry *> merge_premiumize(const std::vector<Entry> &cloud, const std::vector<Entry> &transfers, const GroupLookup &groups) {
	std::unordered_set<std::string> ids;
	for (const Entry &c : cloud) {
		ids.insert(c.id);
		if (const GroupInfo *g = c.group ? groups.group(c.id) : nullptr) {
			for (const FileEntry &f : g->files)
				ids.insert(f.id);
			for (const std::string &id : g->container_ids)
				ids.insert(id);
		}
	}
	std::vector<const Entry *> out;
	for (const Entry &c : cloud)
		out.push_back(&c);
	for (const Entry &t : transfers) {
		// the transfer's result is listed already, and it finished: it would only repeat that entry
		if (t.ready && ids.count(t.target))
			continue;
		out.push_back(&t);
	}
	return out;
}

// ---------- inventories ----------

Inventory inventory_of(const Entry &e) {
	Inventory inv;
	if (e.hosted) {
		inv.known = true;
		inv.files = e.files;
		inv.total = e.size;
		return inv;
	}
	switch (e.source) {
	case Source::Torrents:
	case Source::WebDownloads:
	case Source::Usenet:
	case Source::AdMagnets:
		inv.known = e.has_files;
		inv.files = e.files;
		inv.total = e.size;
		break;
	case Source::RdHistory:
	case Source::AdLinks: {
		FileEntry f;
		f.id = e.id;
		f.path = e.name;
		f.label = e.name;
		f.job_name = e.name;
		f.size = e.size;
		f.link = e.link;
		inv.known = true;
		inv.files.push_back(std::move(f));
		inv.total = e.size;
		break;
	}
	case Source::PmCloud:
	case Source::PmTransfers:
		if (!e.group) {
			FileEntry f;
			f.id = e.target;
			f.path = e.name;
			f.label = e.name;
			f.job_name = e.name;
			f.size = e.size;
			inv.known = true;
			inv.files.push_back(std::move(f));
			inv.total = e.size;
		}
		break;
	default: break;
	}
	return inv;
}

Inventory inventory_from_rd_info(const json::Value &reply) {
	Inventory inv;
	inv.known = true;
	inv.top = reply.str("filename");
	inv.paired = reply.flag("paired");
	inv.total = number_of(reply["bytes"]);
	inv.files = linked_files(reply["files"]);
	for (const json::Value &l : reply["links"].items())
		if (l.is_string())
			inv.links.push_back(l.as_string());
	return inv;
}

Inventory inventory_from_ad_files(const json::Value &reply) {
	Inventory inv;
	inv.known = true;
	inv.files = linked_files(reply["files"]);
	return inv;
}

Inventory inventory_from_group(const GroupInfo &info) {
	Inventory inv;
	inv.known = true;
	inv.files = info.files;
	inv.total = info.total;
	return inv;
}

// ---------- plans ----------

namespace {

int64_t sum_sizes(const std::vector<FileEntry> &files) {
	int64_t total = 0;
	for (const FileEntry &f : files) {
		if (f.size == kUnknown)
			return kUnknown;
		total += f.size;
	}
	return total;
}

Plan refused(const Entry &e, const std::string &why) {
	Plan p;
	p.title = e.name;
	p.why = why;
	return p;
}

// Files these services hand out by link, not by a number of their own
bool needs_link(const Entry &e) { return e.provider == Provider::RealDebrid || e.provider == Provider::AllDebrid; }

std::string join_dir(const std::string &a, const std::string &b) {
	if (a.empty())
		return b;
	return b.empty() ? a : a + "/" + b;
}

// the download for one file: web fileJob, rdJobs, pmFileJob
DownloadSpec file_spec(const Entry &e, const FileEntry &f, const std::string &subdir) {
	DownloadSpec s;
	s.subdir = subdir;
	s.size = f.size > 0 ? f.size : 0;
	switch (e.provider) {
	case Provider::TorBox:
		s.kind = source_key(e.source);
		s.id = e.id;
		s.file_id = f.id;
		s.name = f.job_name;
		break;
	case Provider::RealDebrid:
		s.kind = "rd";
		s.url = f.link;
		s.name = e.source == Source::RdHistory ? e.name : f.job_name;
		break;
	case Provider::AllDebrid:
		s.kind = "ad";
		s.url = f.link;
		s.name = f.job_name;
		break;
	case Provider::Premiumize:
		s.kind = e.hosted ? "pmgfs" : "pmfile";
		s.url = e.hosted ? f.link : f.id;
		if (e.hosted) s.file_id = f.id;
		s.name = f.job_name;
		break;
	}
	return s;
}

// Every file of a torrent that has a link, in the torrent's own folders: under `top`, unless they all are in a folder of that name already
void add_linked(Plan &p, const Entry &e, const std::vector<FileEntry> &files, const std::string &top) {
	bool in_top = true;
	for (const FileEntry &f : files)
		if (f.path.compare(0, top.size() + 1, top + "/") != 0)
			in_top = false;
	for (const FileEntry &f : files) {
		if (f.link.empty())
			continue;
		const std::string d = dir_of(f.path);
		p.jobs.push_back(file_spec(e, f, in_top || files.size() == 1 ? d : join_dir(top, d)));
	}
	p.size = sum_sizes(files);
}

} // namespace

// Keep only the original host link. Download and streamed install resolve
// it again, including after a restart. No signed URL is returned to the title.
std::optional<Entry> hoster_entry(Provider provider, const std::string &key, const std::string &title,
                                  const std::string &link, const json::Value &response) {
	if (provider == Provider::TorBox) {
		auto rows = parse_rows(Source::WebDownloads, response);
		if (rows.size() != 1 || !library_ready(rows.front()) || rows.front().id.empty()) return {};
		rows.front().key = key;
		return std::move(rows.front());
	}
	if (link.empty() || !response["content"].is_array()) return {};
	Entry e;
	e.key = key;
	e.source = provider == Provider::Premiumize ? Source::PmCloud :
	           provider == Provider::RealDebrid ? Source::RdHistory : Source::AdLinks;
	e.provider = provider;
	e.ready = e.has_files = e.hosted = true;
	e.state_text = "ready";
	e.name = title;
	e.link = link;
	for (const auto &row : response["content"].items()) {
		FileEntry f;
		f.id = std::to_string(e.files.size());
		f.path = f.label = row.str("path");
		f.job_name = base_of(f.path);
		if (f.job_name.empty() || f.job_name == "." || f.job_name == "..") return {};
		f.size = number_of(row["size"]);
		f.link = link;
		e.files.push_back(std::move(f));
	}
	if (e.files.empty() || (provider != Provider::Premiumize && e.files.size() != 1)) return {};
	if (e.files.size() == 1) e.name = e.files.front().job_name;
	e.size = sum_sizes(e.files);
	return e;
}

Plan plan_download_all(const Entry &e, const Inventory &inv) {
	if (inv.loading)
		return refused(e, "The files of this item are still loading.");
	if (!inv.error.empty())
		return refused(e, "The files of this item could not be loaded: " + inv.error);
	if (!inv.known)
		return refused(e, "The files of this item have not loaded yet.");
	Plan p;
	p.title = e.name;
	if (e.provider == Provider::RealDebrid && e.source == Source::RdTorrents) {
		const std::string top = inv.top.empty() ? "download" : inv.top;
		if (!inv.paired) {
			for (const std::string &link : inv.links) {
				DownloadSpec s;
				s.kind = "rd";
				s.url = link;
				s.subdir = top;
				p.jobs.push_back(std::move(s));
			}
			p.size = e.size;
		} else {
			add_linked(p, e, inv.files, top);
		}
	} else if (e.source == Source::AdMagnets) {
		add_linked(p, e, inv.files, e.name);
	} else if (e.provider == Provider::TorBox) {
		for (const FileEntry &f : inv.files) {
			const std::string d = dir_of(f.path);
			p.jobs.push_back(file_spec(e, f, d.empty() ? e.name : d));
		}
		p.size = sum_sizes(inv.files);
	} else if (e.provider == Provider::Premiumize && e.group) {
		for (const FileEntry &f : inv.files)
			p.jobs.push_back(file_spec(e, f, join_dir(e.name, dir_of(f.path))));
		p.size = sum_sizes(inv.files);
	} else {
		for (const FileEntry &f : inv.files)
			p.jobs.push_back(file_spec(e, f, std::string()));
		p.size = sum_sizes(inv.files);
	}
	p.files = static_cast<int>(p.jobs.size());
	if (p.jobs.empty())
		return refused(e, "This item has no files.");
	p.ok = true;
	return p;
}

Plan plan_download_file(const Entry &e, const Inventory &inv, size_t index) {
	if (index >= inv.files.size())
		return refused(e, "That file is not in the list.");
	const FileEntry &f = inv.files[index];
	if (needs_link(e) && f.link.empty())
		return refused(e, std::string(provider_title(e.provider)) + " has no link for this file.");
	Plan p;
	p.title = f.job_name.empty() ? e.name : f.job_name;
	p.jobs.push_back(file_spec(e, f, std::string()));
	p.files = 1;
	p.size = f.size;
	p.ok = true;
	return p;
}

// Images go through the resumable downloader, then ShadowMountPlus registers the file in place.
// Never infer an image from the release label when a provider has not identified its files.
Plan plan_image_file(const Entry &e, const Inventory &inv, size_t index) {
	if (!inv.known || inv.loading || !inv.error.empty() || index >= inv.files.size() ||
	    (e.source == Source::RdTorrents && !inv.paired) || !is_disk_image(inv.files[index].path))
		return refused(e, "Choose a disk image with a known file name.");
	Plan p = plan_download_file(e, inv, index);
	if (p.ok) {
		p.title = base_of(inv.files[index].path);
		p.jobs[0].name = p.title;
	}
	return p;
}

Plan plan_download_link(const Entry &e, const Inventory &inv, size_t index) {
	if (index >= inv.links.size())
		return refused(e, "That link is not in the list.");
	Plan p;
	p.title = "Link " + std::to_string(index + 1) + " of " + e.name;
	DownloadSpec s;
	s.kind = "rd";
	s.url = inv.links[index];
	p.jobs.push_back(std::move(s));
	p.files = 1;
	p.ok = true;
	return p;
}

Plan plan_zip(const Entry &e) {
	if (e.provider != Provider::TorBox)
		return refused(e, "Only TorBox can pack an item into one ZIP.");
	Plan p;
	p.title = e.name + ".zip";
	p.zip = true;
	DownloadSpec s;
	s.kind = source_key(e.source);
	s.id = e.id;
	s.name = (e.name.empty() ? std::string("download") : e.name) + ".zip";
	s.size = e.size > 0 ? e.size : 0;
	p.jobs.push_back(std::move(s));
	p.files = 1;
	p.size = e.size;
	p.ok = true;
	return p;
}

namespace {

Plan install_plan(const Entry &e, InstallSpec spec, const std::string &name, int64_t size) {
	Plan p;
	p.kind = Plan::Kind::Install;
	p.title = name;
	spec.name = name;
	p.installs.push_back(std::move(spec));
	p.files = 1;
	p.size = size;
	if (!is_pkg(name)) {
		p.why = "Only .pkg files can be installed.";
		return p;
	}
	p.ok = true;
	return p;
}

} // namespace

Plan plan_install_file(const Entry &e, const Inventory &inv, size_t index) {
	if (index >= inv.files.size())
		return refused(e, "That file is not in the list.");
	const FileEntry &f = inv.files[index];
	InstallSpec s;
	switch (e.provider) {
	case Provider::TorBox:
		s.kind = source_key(e.source);
		s.id = e.id;
		s.file_id = f.id;
		break;
	case Provider::RealDebrid:
	case Provider::AllDebrid:
		if (f.link.empty())
			return refused(e, std::string(provider_title(e.provider)) + " has no link for this file.");
		s.kind = e.provider == Provider::AllDebrid ? "ad" : "rd";
		s.url = f.link;
		break;
	case Provider::Premiumize:
		s.kind = e.hosted ? "pmgfs" : "pmfile";
		s.url = e.hosted ? f.link : f.id;
		if (e.hosted) s.file_id = f.id;
		break;
	}
	Plan p = install_plan(e, std::move(s), e.source == Source::RdHistory ? e.name : f.job_name, f.size);
	// the .pkg test is on the file's path, as in the web page (a TorBox short name may not end in .pkg)
	if (!p.ok && is_pkg(f.path)) {
		p.ok = true;
		p.why.clear();
	}
	return p;
}

Plan plan_install_link(const Entry &e, const Inventory &inv, size_t index) {
	if (index >= inv.links.size())
		return refused(e, "That link is not in the list.");
	InstallSpec s;
	s.kind = "rd";
	s.url = inv.links[index];
	return install_plan(e, std::move(s), e.name, e.size);
}

Plan plan_install_all(const Entry &e, const Inventory &inv) {
	if (inv.loading || !inv.known || !inv.error.empty() || !inv.paired || inv.files.empty())
		return refused(e, "The files of this item have not loaded yet.");
	Plan all;
	all.kind = Plan::Kind::Install;
	for (size_t i = 0; i < inv.files.size(); i++) {
		Plan one = plan_install_file(e, inv, i);
		if (!one.ok)
			return refused(e, one.why);
		all.installs.push_back(std::move(one.installs[0]));
	}
	all.files = static_cast<int>(all.installs.size());
	all.title = all.files == 1 ? all.installs[0].name : e.name;
	all.size = sum_sizes(inv.files);
	all.ok = true;
	return all;
}

std::vector<ActSpec> library_actions(const Entry &e, const Inventory &inv) {
	using What = ActSpec::What;
	if (!inv.error.empty())
		return {{What::Retry, "Try again", true, true}};
	if (inv.loading || !inv.known)
		return {{What::DownloadAll, "Download all", true, false}};
	std::vector<ActSpec> acts;
	Capabilities cap = capabilities(e);
	if (e.source == Source::RdTorrents && inv.paired && !inv.files.empty()) {
		cap.multiple = e.links.size() > 1 || inv.files.size() > 1;
		cap.single_pkg = !cap.multiple && is_pkg(inv.files.front().path);
	}
	if (cap.multiple) {
		const bool install = plan_install_all(e, inv).ok;
		if (install)
			acts.push_back({What::InstallAll, inv.files.size() == 1 ? "Install" : "Install all", true, true});
		acts.push_back({What::DownloadAll, "Download all", !install, true});
		if (cap.zip)
			acts.push_back({What::Zip, "As one ZIP", false, true});
		return acts;
	}
	if (inv.files.size() == 1 && is_disk_image(inv.files[0].path) && plan_image_file(e, inv, 0).ok)
		acts.push_back({What::InstallImage, "Install", true, true});
	else if (cap.single_pkg)
		acts.push_back({What::Install, "Install", true, true});
	acts.push_back({What::Download, "Download", acts.empty(), true});
	return acts;
}

// ---------- queuing ----------

QueueRun::QueueRun(std::vector<DownloadSpec> jobs, std::string folder) : jobs_(std::move(jobs)), folder_(std::move(folder)) {
	for (DownloadSpec &j : jobs_)
		j.folder = folder_;
}

Request QueueRun::space_request(size_t from, bool drives) const {
	int64_t need = 0, archive = 0, largest = 0;
	for (size_t i = from; i < jobs_.size(); i++) {
		const DownloadSpec &j = jobs_[i];
		need += j.size;
		largest = std::max(largest, j.size);
		if (is_archive(j.name.empty() ? j.url : j.name))
			archive += j.size;
	}
	return api::space(folder_, need, archive, need > 0 ? static_cast<int64_t>(jobs_.size() - from) : 0, largest, drives);
}

std::optional<Request> QueueRun::next() {
	if (phase_ == Phase::Space) {
		bool sized = false;
		for (const DownloadSpec &j : jobs_)
			sized |= j.size > 0;
		if (sized) {
			waiting_for_ = Phase::Space;
			phase_ = Phase::Wait;
			return space_request(0, true);
		}
		phase_ = Phase::Post;
	}
	if (phase_ == Phase::Where) {
		waiting_for_ = Phase::Where;
		phase_ = Phase::Wait;
		return space_request(at_, true);
	}
	if (phase_ == Phase::Post) {
		if (!why_.empty() || at_ >= jobs_.size()) {
			phase_ = Phase::Done;
			return std::nullopt;
		}
		waiting_for_ = Phase::Post;
		phase_ = Phase::Wait;
		return api::download(jobs_[at_]);
	}
	return std::nullopt;
}

void QueueRun::accept(const Reply &reply) {
	if (phase_ != Phase::Wait)
		return;
	if (waiting_for_ == Phase::Space) {
		// an answer that says it will not fit stops the run; a failed check does not (the service checks each download again)
		if (reply.ok && !reply.json["fits"].as_bool(true)) {
			answer_ = parse_space(reply.json);
			blocked_ = true;
			why_ = "Not enough space in " + folder_ + ": needs " + format_bytes(reply.json.integer("need")) + ", " +
			       format_bytes(reply.json.integer("free")) + " free.";
		}
		phase_ = why_.empty() ? Phase::Post : Phase::Done;
		return;
	}
	if (waiting_for_ == Phase::Where) {
		// where else the rest would go; without an answer the owner still offers the folder picker
		if (reply.ok)
			answer_ = parse_space(reply.json);
		phase_ = Phase::Done;
		return;
	}
	if (reply.ok)
		queued_++;
	else if (reply.nospace) {
		why_ = "In " + folder_ + ": " + reply.error + ".";
		refusal_ = why_;
		blocked_ = true;
		phase_ = Phase::Where;
		return;
	} else
		last_ = reply.error;
	at_++;
	phase_ = Phase::Post;
}

std::string QueueRun::message() const {
	if (!why_.empty())
		return queued_ > 0 ? "Queued " + std::to_string(queued_) + "; the rest did not fit. " + why_ : "Not queued. " + why_;
	if (queued_ > 0) {
		std::string m = "Queued " + std::to_string(queued_) + (queued_ == 1 ? " download" : " downloads") + " to " + folder_;
		if (!last_.empty())
			m += " (some failed: " + last_ + ")";
		return m;
	}
	return last_.empty() ? "Nothing was queued." : "Not queued: " + last_;
}

// ---------- installing ----------

InstallRun::InstallRun(std::vector<InstallSpec> specs) {
	for (InstallSpec &s : specs)
		items_.push_back({std::move(s), {}, {}, {}, {}, {}});
	if (items_.empty())
		phase_ = Phase::Done;
}

std::optional<Request> InstallRun::next() {
	if (waiting_)
		return std::nullopt;
	if (phase_ == Phase::Check) {
		waiting_ = true;
		return api::install_check(items_[at_].spec);
	}
	if (phase_ == Phase::Add) {
		waiting_ = true;
		return api::install(items_[order_[at_]].spec);
	}
	return std::nullopt;
}

void InstallRun::accept(const Reply &reply) {
	if (!waiting_)
		return;
	waiting_ = false;
	if (reply.unreachable || reply.status == 503) {   // not about this package: none of the others would get through either
		stop_ = reply.error;
		no_helper_ = !reply.unreachable;
		stopped_checking_ = phase_ == Phase::Check;
		phase_ = Phase::Done;
		return;
	}
	if (phase_ == Phase::Check) {
		Item &item = items_[at_];
		const json::Value &refuse = reply.json["refuse"];
		item.kind = reply.json.str("kind");
		item.title_id = reply.json.str("title_id");
		item.questions.clear();
		item.spec.accept.clear();
		item.refused = reply.ok ? refuse.str("text") : reply.error;
		item.refused_code = reply.ok ? refuse.str("code") : std::string();
		const json::Value &questions = reply.json["questions"];
		for (size_t i = 0; i < questions.size(); i++) {
			item.questions.push_back(questions.at(i).str("text"));
			item.spec.accept += (i ? "," : "") + questions.at(i).str("code");
		}
		if (++at_ == items_.size())
			checked();
		return;
	}
	if (reply.ok)
		added_++;
	else
		last_ = reply.error;
	if (++at_ == order_.size())
		phase_ = Phase::Done;
}

void InstallRun::checked() {
	for (Item &item : items_)
		if (item.refused_code == "base_missing")
			for (const Item &base : items_)
				if (base.kind == "base" && base.refused.empty() && base.title_id == item.title_id) {
					item.refused.clear();
					item.refused_code.clear();
					break;
				}
	order_.clear();
	for (const bool bases : {true, false})
		for (size_t i = 0; i < items_.size(); i++)
			if (items_[i].refused.empty() && (items_[i].kind == "base") == bases)
				order_.push_back(i);
	phase_ = Phase::Ask;
}

void InstallRun::go() {
	if (!ready())
		return;
	at_ = 0;
	phase_ = Phase::Add;
}

void InstallRun::retry() {
	if (!stopped())
		return;
	stop_.clear();
	no_helper_ = false;
	phase_ = stopped_checking_ ? Phase::Check : Phase::Add;
}

bool InstallRun::asks() const {
	return ready() && std::any_of(order_.begin(), order_.end(), [this](size_t i) { return !items_[i].questions.empty(); });
}

std::vector<std::string> InstallRun::notes() const {
	std::vector<std::string> out;
	for (const Item &item : items_) {
		const std::string who = items_.size() > 1 ? base_of(item.spec.name) + ": " : std::string();
		for (const std::string &q : item.questions)
			if (item.refused.empty())
				out.push_back(who + q);
		if (!item.refused.empty())
			out.push_back(who + item.refused);
	}
	return out;
}

std::string InstallRun::result() const {
	if (!stop_.empty())
		return stop_;
	if (total() == 1)
		return added_ ? "Installing " + items_[0].spec.name + " on the PS5. Progress shows in Install." : "Not started: " + (last_.empty() ? items_[0].refused : last_);
	if (!added_)
		return "Not started: " + last_;
	const std::string added = std::to_string(added_) + (added_ == 1 ? " package added" : " packages added");
	return added_ == total() ? added + ". Progress shows in Install." : added + ", " + std::to_string(total() - added_) + " left out";
}

} // namespace dm::lib
