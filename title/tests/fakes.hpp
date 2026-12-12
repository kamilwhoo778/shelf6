// Fakes for the supervisor and the worker: a clock that only moves when told, and a network that answers from a table.
#pragma once

#include "daemon.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace dm;

struct FakeClock : Clock {
	int64_t t = 1000;
	int64_t now_ms() override { return t; }
};

struct FakeNet : Net {
	std::map<int, ProbeResult> ports;
	SendResult send_result{SendStatus::Sent, ""};
	std::vector<std::string> sent;
	int probes = 0;
	std::function<void(FakeNet &)> on_send;

	ProbeResult health(int port) override {
		probes++;
		auto it = ports.find(port);
		return it == ports.end() ? ProbeResult() : it->second;
	}
	SendResult send_elf(const std::string &path) override {
		sent.push_back(path);
		if (send_result.ok() && on_send)
			on_send(*this);
		return send_result;
	}
	void service(int port, const std::string &version) {
		ProbeResult p;
		p.kind = ProbeKind::DebridManager;
		p.health.ok = true;
		p.health.app = kAppName;
		p.health.version = version;
		p.health.port = port;
		p.health.protocol = kProtocol;
		ports[port] = p;
	}
	void foreign(int port) {
		ProbeResult p;
		p.kind = ProbeKind::Foreign;
		ports[port] = p;
	}
	void gone(int port) { ports.erase(port); }
};

