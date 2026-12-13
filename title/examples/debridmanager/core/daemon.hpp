// How the title finds, starts and replaces the Debrid Manager service (the resident debrid-manager.elf).
// The supervisor is a state machine over two small interfaces, a clock and a network, so the tests run
// every path without sockets or sleeping. LoopbackNet is the real network.
#pragma once

#include "json.hpp"
#include "version.hpp"

#include <cstdint>
#include <set>
#include <string>

namespace dm {

inline constexpr int kFirstPort = 8089;
inline constexpr int kLastPort = 8098;
inline constexpr int kLoaderPort = 9021;
inline constexpr int kStartTimeoutMs = 15000;
inline constexpr int64_t kMaxElfBytes = 64ll << 20;
inline constexpr const char *kBundledElf = "/app0/assets/debrid-manager.elf";
// What the startup screen says when the bundled service cannot be started because no payload loader answers (user-approved words)
inline constexpr const char *kNoLoaderText = "Debrid Manager needs a background service, and can't find a payload loader to start it.";
// How often the startup screen looks again for a payload loader (and for a service that started by itself) while none answers
inline constexpr int kLoaderWatchMs = 2000;

// ---------- versions ----------

// Numeric, dotted: 2.10 is newer than 2.9, a missing component counts as 0 ("2.0" equals "2.0.0").
// Text that is not such a version is older than every valid one (and equal to other invalid text).
// Returns -1 when a is older than b, 0 when equal, 1 when newer.
int compare_versions(const std::string &a, const std::string &b);
bool valid_version(const std::string &v);

// ---------- what /api/health says ----------

struct Health {
	bool ok = false;
	std::string app;
	std::string version;
	std::string mode;
	int protocol = 0;
	int pid = 0;
	int port = 0;
	int64_t uptime_s = 0;
	int64_t title_seen_ms_ago = -1;
	// New at every start of the service (job numbers start again at 1 then). Empty for a service that does not say.
	std::string boot_id;
};

Health parse_health(const json::Value &doc);

enum class ProbeKind {
	Down,           // nothing answers on that port
	DebridManager,  // the service
	Foreign,        // something else holds the port
};

struct ProbeResult {
	ProbeKind kind = ProbeKind::Down;
	Health health; // set when kind is DebridManager
};

enum class SendStatus { Sent, Missing, NotElf, TooLarge, NoLoader, Failed };

struct SendResult {
	SendStatus status = SendStatus::Failed;
	std::string detail; // technical text for the log
	bool ok() const { return status == SendStatus::Sent; }
};

// ---------- the interfaces the state machine runs on ----------

class Clock {
public:
	virtual ~Clock() = default;
	virtual int64_t now_ms() = 0;
};

class SteadyClock : public Clock {
public:
	int64_t now_ms() override;
};

class Net {
public:
	virtual ~Net() = default;
	virtual ProbeResult health(int port) = 0;
	virtual SendResult send_elf(const std::string &path) = 0;
};

// The real network: GET /api/health on 127.0.0.1, and the ELF loader at 127.0.0.1:loader_port.
class LoopbackNet : public Net {
public:
	explicit LoopbackNet(int loader_port = kLoaderPort) : loader_port_(loader_port) {}
	ProbeResult health(int port) override;
	SendResult send_elf(const std::string &path) override;

private:
	int loader_port_;
};

// Checks the file before it goes to the loader: it must exist, start with the ELF magic, and be at most 64 MiB.
SendResult check_elf(const std::string &path, int64_t *size = nullptr);

// ---------- the supervisor ----------

enum class DaemonState {
	Probing,    // looking for a running service
	Starting,   // none runs: the bundled ELF goes to the loader on the next tick
	Waiting,    // the ELF was sent (or the service went quiet): waiting for /api/health, up to 15 s
	Connected,  // a service of the right version answers
	Replacing,  // an older service runs: the bundled ELF goes to the loader on the next tick
	Failed,     // see reason()
};

const char *state_name(DaemonState s);

struct SupervisorConfig {
	int first_port = kFirstPort;
	int last_port = kLastPort;
	std::string elf_path = kBundledElf;
	std::string bundled_version = kAppVersion;
	int start_timeout_ms = kStartTimeoutMs;
	int lost_after_misses = 3; // answers missed in a row before a connected service counts as gone
	int protocol = kProtocol;  // the protocol this title speaks (the service's DM_PROTOCOL): another one is not used
	// After the service was asked to restart as a newer version (hold_start), the bundled ELF is not sent for this long:
	// the service is briefly absent while the new copy takes over, and sending the older bundled one then would win
	int hold_start_ms = 30000;
	// Failed because no payload loader answers: look again this often, for the loader and for a service that appeared by itself
	int loader_watch_ms = kLoaderWatchMs;
};

// What the screens need to know, as a plain copy
struct DaemonStatus {
	DaemonState state = DaemonState::Probing;
	std::string reason;   // plain language, set when state is Failed
	std::string warning;  // plain language, set when connected but something is off (an older service stays)
	int port = 0;         // where the service answers, 0 when unknown
	Health health;        // the latest answer from the service
	bool replaced = false;  // the bundled ELF went to the loader to replace an older service
	bool started = false;   // the bundled ELF went to the loader because no service ran
	// Failed because no payload loader answers on port 9021 (and no service runs): the startup screen says so shortly, offers Getting started
	// and Try again, and the supervisor keeps looking by itself (a loader that answers gets the bundled ELF, a service that appears is used)
	bool no_loader = false;
};

// Call tick() repeatedly (about every 250 ms while the state is not Connected, every 2 s when it is).
// It starts or replaces the service at most once per launch. While Failed for want of a payload loader (status().no_loader) it looks
// again by itself every loader_watch_ms: a service that has appeared is used, a loader that answers gets the bundled ELF (as retry() would).
class Supervisor {
public:
	Supervisor(Net &net, Clock &clock, SupervisorConfig config = SupervisorConfig());

	void tick();
	// After a failure: look again. A service already started or replaced this launch is not sent again.
	void retry();
	// The service is being replaced by a newer one (its own update): wait for it instead of starting the bundled one
	void hold_start();

	DaemonState state() const { return status_.state; }
	const DaemonStatus &status() const { return status_; }
	// The state changes on the next tick without waiting: the worker ticks again at once
	bool transitional() const { return status_.state == DaemonState::Starting || status_.state == DaemonState::Replacing; }
	bool elf_sent() const { return elf_sent_; }
	int sends() const { return sends_; }

private:
	struct Scan {
		bool found = false;
		ProbeResult best;   // the service on the lowest port that has one
		int port = 0;
		int foreign = 0;
		int first_foreign = 0;
		int ports = 0;
	};
	Scan scan();
	void fail(const std::string &reason);
	void note_outcome(const std::string &text);
	void connect(const Scan &s);
	bool incompatible(const Health &h) const { return h.protocol != config_.protocol; }
	void fail_incompatible(const Health &h);
	// Do not send the bundled ELF: a newer service was seen this launch, or one is being installed
	bool holding() const;
	void begin_wait(bool lost);
	void do_send(bool replacing);
	void apply_send(const SendResult &r, bool replacing);
	void watch_for_loader();
	std::string send_reason(const SendResult &r, bool replacing) const;
	bool new_enough(const Health &h) const;

	Net &net_;
	Clock &clock_;
	SupervisorConfig config_;
	DaemonStatus status_;
	bool elf_sent_ = false;
	int sends_ = 0;
	bool waiting_for_replacement_ = false;
	bool lost_ = false;
	std::string highest_seen_;   // the newest service version that answered this launch
	int64_t hold_until_ms_ = 0;
	int64_t deadline_ms_ = 0;
	int64_t next_watch_ms_ = 0;
	int misses_ = 0;
	std::set<std::string> outcomes_logged_;
};

} // namespace dm
