// A throw-away TCP listener on 127.0.0.1 for the host tests: it records what a client sends, or drops it.
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

class Listener {
public:
	enum Mode { Record, DropAtOnce };

	explicit Listener(Mode mode = Record) : mode_(mode) {
		fd_ = socket(AF_INET, SOCK_STREAM, 0);
		int one = 1;
		setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = 0;
		bind(fd_, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
		socklen_t len = sizeof addr;
		getsockname(fd_, reinterpret_cast<sockaddr *>(&addr), &len);
		port_ = ntohs(addr.sin_port);
		listen(fd_, 4);
		thread_ = std::thread([this] { run(); });
	}
	~Listener() {
		stop_ = true;
		if (thread_.joinable())
			thread_.join();
		close(fd_);
	}

	int port() const { return port_; }
	// Waits until a client has connected and closed; false on timeout
	bool wait_done(int timeout_ms = 5000) {
		for (int i = 0; i < timeout_ms / 5; i++) {
			if (done_)
				return true;
			usleep(5000);
		}
		return done_;
	}
	std::string received() {
		std::lock_guard<std::mutex> lock(mutex_);
		return data_;
	}

private:
	void run() {
		while (!stop_) {
			pollfd p{fd_, POLLIN, 0};
			if (poll(&p, 1, 20) <= 0)
				continue;
			int client = accept(fd_, nullptr, nullptr);
			if (client < 0)
				continue;
			if (mode_ == Record) {
				char buf[65536];
				while (!stop_) {
					pollfd c{client, POLLIN, 0};
					if (poll(&c, 1, 50) <= 0)
						continue;
					ssize_t n = recv(client, buf, sizeof buf, 0);
					if (n <= 0)
						break;
					std::lock_guard<std::mutex> lock(mutex_);
					data_.append(buf, static_cast<size_t>(n));
				}
			}
			close(client);
			done_ = true;
		}
	}

	Mode mode_;
	int fd_ = -1;
	int port_ = 0;
	std::atomic<bool> stop_{false};
	std::atomic<bool> done_{false};
	std::mutex mutex_;
	std::string data_;
	std::thread thread_;
};

// A port nothing listens on: bound once, then closed
inline int unused_port() {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in addr{};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
	socklen_t len = sizeof addr;
	getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len);
	int port = ntohs(addr.sin_port);
	close(fd);
	return port;
}
