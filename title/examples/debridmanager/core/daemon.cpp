#include "daemon.hpp"

#include "http.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>

#include <sys/socket.h>
#include <sys/stat.h>

namespace dm {

// ---------- versions ----------

namespace {

bool split_version(const std::string &v, std::vector<std::string> &parts) {
	parts.clear();
	if (v.empty())
		return false;
	size_t start = 0;
	while (true) {
		size_t dot = v.find('.', start);
		std::string part = v.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
		if (part.empty() || part.find_first_not_of("0123456789") != std::string::npos)
			return false;
		size_t nz = part.find_first_not_of('0');
		parts.push_back(nz == std::string::npos ? "0" : part.substr(nz));
		if (dot == std::string::npos)
			return true;
		start = dot + 1;
	}
}

// Digit strings without leading zeros: longer is bigger, else compare as text
int compare_digits(const std::string &a, const std::string &b) {
	if (a.size() != b.size())
		return a.size() < b.size() ? -1 : 1;
	int c = a.compare(b);
	return c < 0 ? -1 : c > 0 ? 1 : 0;
}

} // namespace

bool valid_version(const std::string &v) {
	std::vector<std::string> parts;
	return split_version(v, parts);
}

int compare_versions(const std::string &a, const std::string &b) {
	std::vector<std::string> pa, pb;
	bool va = split_version(a, pa), vb = split_version(b, pb);
	if (!va || !vb)
		return va == vb ? 0 : va ? 1 : -1;
	size_t n = pa.size() > pb.size() ? pa.size() : pb.size();
	for (size_t i = 0; i < n; i++) {
		int c = compare_digits(i < pa.size() ? pa[i] : "0", i < pb.size() ? pb[i] : "0");
		if (c)
			return c;
	}
	return 0;
}

// ---------- health ----------

Health parse_health(const json::Value &doc) {
	Health h;
	h.ok = doc.flag("ok");
	h.app = doc.str("app");
	h.version = doc.str("version");
	h.mode = doc.str("mode");
	h.protocol = static_cast<int>(doc.integer("protocol"));
	h.pid = static_cast<int>(doc.integer("pid"));
	h.port = static_cast<int>(doc.integer("port"));
	h.uptime_s = doc.integer("uptime_s");
	h.title_seen_ms_ago = doc.integer("title_seen_ms_ago", -1);
	h.boot_id = doc.str("boot_id");
	return h;
}

int64_t SteadyClock::now_ms() { return steady_ms(); }

const char *state_name(DaemonState s) {
	switch (s) {
	case DaemonState::Probing: return "probing";
	case DaemonState::Starting: return "starting";
	case DaemonState::Waiting: return "waiting";
	case DaemonState::Connected: return "connected";
	case DaemonState::Replacing: return "replacing";
	case DaemonState::Failed: return "failed";
	}
	return "probing";
}

// ---------- the real network ----------

ProbeResult LoopbackNet::health(int port) {
	ProbeResult result;
	HttpOptions options;
	options.connect_timeout_ms = 300;
	options.total_timeout_ms = 1200;
	options.max_body = 64 * 1024; // a health answer is tiny; a bigger one is not ours
	HttpResponse r = http_request(port, "GET", "/api/health", std::string(), options);
	if (!r.connected) {
		result.kind = ProbeKind::Down;
		return result;
	}
	json::ParseResult doc = json::parse(r.body);
	if (r.error.empty() && r.status == 200 && doc.ok && doc.value.is_object()) {
		Health h = parse_health(doc.value);
		if (h.ok && h.app == kAppName) {
			result.kind = ProbeKind::DebridManager;
			result.health = h;
			return result;
		}
	}
	// Something accepted the connection but is not the service
	result.kind = ProbeKind::Foreign;
	return result;
}

SendResult check_elf(const std::string &path, int64_t *size_out) {
	SendResult r;
	struct stat st;
	if (path.empty() || stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
		r.status = SendStatus::Missing;
		r.detail = "no file at " + path;
		return r;
	}
	if (st.st_size > kMaxElfBytes) {
		r.status = SendStatus::TooLarge;
		r.detail = "the file is larger than 64 MiB";
		return r;
	}
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f) {
		r.status = SendStatus::Missing;
		r.detail = std::string("cannot open the file: ") + std::strerror(errno);
		return r;
	}
	unsigned char magic[4] = {0, 0, 0, 0};
	size_t got = std::fread(magic, 1, 4, f);
	std::fclose(f);
	if (got != 4 || magic[0] != 0x7F || magic[1] != 'E' || magic[2] != 'L' || magic[3] != 'F') {
		r.status = SendStatus::NotElf;
		r.detail = "the file does not start with the ELF magic";
		return r;
	}
	if (size_out)
		*size_out = st.st_size;
	r.status = SendStatus::Sent;
	return r;
}

SendResult LoopbackNet::send_elf(const std::string &path) {
	int64_t size = 0;
	SendResult checked = check_elf(path, &size);
	if (!checked.ok())
		return checked;

	SendResult r;
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f) {
		r.status = SendStatus::Missing;
		r.detail = std::string("cannot open the file: ") + std::strerror(errno);
		return r;
	}
	std::string error;
	int fd = connect_loopback(loader_port_, 1000, error);
	if (fd < 0) {
		std::fclose(f);
		r.status = SendStatus::NoLoader;
		r.detail = error;
		return r;
	}
	const int64_t deadline = steady_ms() + 30000;
	char buf[32768];
	size_t n;
	bool ok = true;
	int err = 0;
	while (ok && (n = std::fread(buf, 1, sizeof buf, f)) > 0) {
		ok = send_all(fd, buf, n, deadline, loader_port_);
		if (!ok)
			err = errno; // before anything else can change it
	}
	std::fclose(f);
	if (ok) {
		// The loader reads until the stream ends, then starts the program
		shutdown(fd, SHUT_WR);
	}
	close_socket(fd);
	if (!ok) {
		r.status = SendStatus::Failed;
		r.detail = "the loader stopped taking the file (error " + std::to_string(err) + ", " + std::strerror(err) + ")";
		return r;
	}
	r.status = SendStatus::Sent;
	return r;
}

// ---------- the supervisor ----------

Supervisor::Supervisor(Net &net, Clock &clock, SupervisorConfig config) : net_(net), clock_(clock), config_(std::move(config)) {}

Supervisor::Scan Supervisor::scan() {
	Scan s;
	for (int port = config_.first_port; port <= config_.last_port; port++) {
		s.ports++;
		ProbeResult p = net_.health(port);
		if (p.kind == ProbeKind::DebridManager && (highest_seen_.empty() || compare_versions(p.health.version, highest_seen_) > 0))
			highest_seen_ = p.health.version;
		if (p.kind == ProbeKind::DebridManager && !s.found) {
			s.found = true;
			s.best = p;
			s.port = port;
		} else if (p.kind == ProbeKind::Foreign) {
			if (!s.foreign++)
				s.first_foreign = port;
		}
	}
	return s;
}

// What the supervisor found or did, once per launch for each distinct line: klog is the only place to read it on the console
void Supervisor::note_outcome(const std::string &text) {
	if (outcomes_logged_.insert(text).second)
		log_line("service: " + text);
}

void Supervisor::fail(const std::string &reason) {
	status_.state = DaemonState::Failed;
	status_.reason = reason;
	status_.port = 0;
	status_.no_loader = false;   // only apply_send says so
}

bool Supervisor::new_enough(const Health &h) const { return compare_versions(h.version, config_.bundled_version) >= 0; }

// A service that speaks another protocol is not used: the title would send it requests it does not understand
void Supervisor::fail_incompatible(const Health &h) {
	status_.health = h;
	fail("The Debrid Manager service on this console does not match this app (it speaks version " + std::to_string(h.protocol) +
	     ", this app version " + std::to_string(config_.protocol) +
	     "). Install the newest release of both, then choose Try again.");
}

bool Supervisor::holding() const {
	if (clock_.now_ms() < hold_until_ms_)
		return true;
	return !highest_seen_.empty() && compare_versions(highest_seen_, config_.bundled_version) > 0;
}

void Supervisor::hold_start() { hold_until_ms_ = clock_.now_ms() + config_.hold_start_ms; }

void Supervisor::connect(const Scan &s) {
	if (incompatible(s.best.health)) {
		fail_incompatible(s.best.health);
		return;
	}
	note_outcome("found it on port " + std::to_string(s.port) + " (version " + s.best.health.version + ")");
	status_.state = DaemonState::Connected;
	status_.port = s.port;
	status_.health = s.best.health;
	status_.reason.clear();
	status_.no_loader = false;
	misses_ = 0;
	waiting_for_replacement_ = false;
	lost_ = false;
}

void Supervisor::begin_wait(bool lost) {
	status_.state = DaemonState::Waiting;
	status_.port = 0;
	lost_ = lost;
	deadline_ms_ = clock_.now_ms() + config_.start_timeout_ms;
	if (lost && hold_until_ms_ > deadline_ms_)
		deadline_ms_ = hold_until_ms_; // a newer service is on its way: give it the time it was asked to be held for
}

// replacing: the older service is still running and there is no Try again button, so the way out is to reopen the app
std::string Supervisor::send_reason(const SendResult &r, bool replacing) const {
	const std::string then = replacing ? ", then reopen Debrid Manager." : ", then choose Try again.";
	switch (r.status) {
	case SendStatus::Missing: return "The Debrid Manager service is missing from this app";
	case SendStatus::NotElf:
	case SendStatus::TooLarge: return "The Debrid Manager service in this app is damaged";
	case SendStatus::NoLoader:
		if (replacing)
			return "The running service is older than this app. Start a payload loader, or update Debrid Manager in Payload Manager, then "
			       "reopen Debrid Manager.";
		return kNoLoaderText;
	default:
		return "The payload loader did not accept the Debrid Manager service. Start it again" + then;
	}
}

void Supervisor::do_send(bool replacing) { apply_send(net_.send_elf(config_.elf_path), replacing); }

void Supervisor::apply_send(const SendResult &r, bool replacing) {
	switch (r.status) {
	case SendStatus::Sent: note_outcome(replacing ? "sent the bundled file to the payload loader to replace the older one" : "sent the bundled file to the payload loader"); break;
	case SendStatus::NoLoader: note_outcome("the payload loader is not reachable: " + r.detail); break;
	case SendStatus::Failed: note_outcome("the payload loader refused the bundled file: " + r.detail); break;
	default: note_outcome("the bundled file cannot be sent: " + r.detail); break;
	}
	if (!r.ok()) {
		if (replacing) {
			// The older service still works: stay with it and say why it was not replaced
			if (incompatible(status_.health)) {
				fail_incompatible(status_.health);
				return;
			}
			status_.state = DaemonState::Connected;
			// With no loader the text says it all (the service is older than this app); the others say it could not be updated first
			status_.warning = r.status == SendStatus::NoLoader ? send_reason(r, true) : "The Debrid Manager service could not be updated. " + send_reason(r, true);
			return;
		}
		fail(send_reason(r, false));
		if (r.status == SendStatus::NoLoader) {
			status_.no_loader = true;
			next_watch_ms_ = clock_.now_ms() + config_.loader_watch_ms;
			note_outcome("no payload loader answers: looking again every " + std::to_string(config_.loader_watch_ms / 1000) + " seconds");
		}
		return;
	}
	elf_sent_ = true;
	sends_++;
	status_.warning.clear();
	status_.reason.clear();
	status_.no_loader = false;
	if (replacing) {
		status_.replaced = true;
		waiting_for_replacement_ = true;
	} else {
		status_.started = true;
	}
	begin_wait(false);
}

// Failed for want of a loader: every loader_watch_ms, is there a service now (Payload Manager started it)? If not, offer the bundled
// ELF to the loader again: nothing happens on the loader's side while none listens, and once one does it is what Try again sends.
// Ticks in between do nothing, so neither the network nor the log is busier than once per interval (note_outcome says each line once).
void Supervisor::watch_for_loader() {
	if (clock_.now_ms() < next_watch_ms_)
		return;
	next_watch_ms_ = clock_.now_ms() + config_.loader_watch_ms;
	Scan s = scan();
	if (s.found) {
		// A service came up by itself: take the road Try again would, which uses it (or replaces it, if older)
		status_.state = DaemonState::Probing;
		status_.reason.clear();
		status_.no_loader = false;
		tick();
		return;
	}
	apply_send(net_.send_elf(config_.elf_path), false);
}

void Supervisor::retry() {
	if (status_.state != DaemonState::Failed)
		return;
	status_.state = DaemonState::Probing;
	status_.reason.clear();
	status_.no_loader = false;
}

void Supervisor::tick() {
	switch (status_.state) {
	case DaemonState::Probing: {
		Scan s = scan();
		if (s.found) {
			if (new_enough(s.best.health) || status_.replaced) {
				connect(s);
				if (status_.state == DaemonState::Connected && !new_enough(s.best.health))
					status_.warning = "The Debrid Manager service could not be updated; the older version keeps running.";
				return;
			}
			// An older service runs: replace it, once per launch
			status_.port = s.port;
			status_.health = s.best.health;
			status_.state = DaemonState::Replacing;
			return;
		}
		if (s.foreign == s.ports && s.ports > 0) {
			fail("Another program uses port " + std::to_string(s.first_foreign));
			return;
		}
		if (elf_sent_ || holding()) {
			begin_wait(true); // started already this launch, or a newer one was seen or is coming: wait for it, do not send
			return;
		}
		status_.state = DaemonState::Starting;
		return;
	}
	case DaemonState::Starting:
		do_send(false);
		return;
	case DaemonState::Replacing:
		do_send(true);
		return;
	case DaemonState::Waiting: {
		Scan s = scan();
		if (s.found && (!waiting_for_replacement_ || new_enough(s.best.health))) {
			connect(s);
			return;
		}
		if (clock_.now_ms() >= deadline_ms_) {
			if (s.found) { // the older service never gave way: keep using it
				connect(s);
				if (status_.state == DaemonState::Connected)
					status_.warning = "The Debrid Manager service could not be updated; the older version keeps running.";
				return;
			}
			fail(lost_ ? "The Debrid Manager service stopped answering"
			           : "The service did not start within " + std::to_string(config_.start_timeout_ms / 1000) + " seconds");
		}
		return;
	}
	case DaemonState::Connected: {
		ProbeResult p = net_.health(status_.port);
		if (p.kind == ProbeKind::DebridManager) {
			if (incompatible(p.health)) {
				fail_incompatible(p.health);
				return;
			}
			status_.health = p.health;
			misses_ = 0;
			if (highest_seen_.empty() || compare_versions(p.health.version, highest_seen_) > 0)
				highest_seen_ = p.health.version;
			return;
		}
		if (++misses_ >= config_.lost_after_misses) {
			// Gone: look again. The bundled ELF goes out only if it has not been sent this launch.
			status_.health = Health();
			status_.port = 0;
			status_.state = DaemonState::Probing;
		}
		return;
	}
	case DaemonState::Failed:
		if (status_.no_loader)
			watch_for_loader();
		return;
	}
}

} // namespace dm
