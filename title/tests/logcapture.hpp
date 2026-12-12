// Captures the title's log lines (http.hpp: set_log_sink) for a host test; standard error is put back when it goes out of scope.
#pragma once

#include "http.hpp"

#include <mutex>
#include <string>
#include <vector>

struct LogCapture {
	std::mutex mutex;
	std::vector<std::string> lines;
	LogCapture() {
		dm::set_log_sink([this](const std::string &line) {
			std::lock_guard<std::mutex> lock(mutex);
			lines.push_back(line);
		});
	}
	~LogCapture() { dm::set_log_sink(nullptr); }
	std::vector<std::string> all() {
		std::lock_guard<std::mutex> lock(mutex);
		return lines;
	}
};
