#include "source.hpp"

#include <algorithm>

namespace dm {

namespace {
TransportFactory loopback_factory() {
	return [](int port) -> std::unique_ptr<Transport> { return std::make_unique<LoopbackTransport>(port); };
}
} // namespace

WorkerSource::WorkerSource() : worker_(net_, clock_, SupervisorConfig(), loopback_factory()) {
	// The title-presence beat: a plain GET /api/health with the title's header, from a thread of its own (http_request sends it)
	worker_.set_heartbeat([](int port) {
		HttpOptions options;
		options.connect_timeout_ms = 300;
		options.total_timeout_ms = 1500;
		options.max_body = 64 * 1024;
		http_request(port, "GET", "/api/health", std::string(), options);
	});
	worker_.start();
}

WorkerSource::~WorkerSource() {
	worker_.stop();
}

FixedSource::FixedSource(Snapshot first) : current_(std::make_shared<const Snapshot>(std::move(first))) {}

FixedSource &FixedSource::at(double seconds, Snapshot next) {
	steps_.push_back({seconds, std::make_shared<const Snapshot>(std::move(next))});
	std::stable_sort(steps_.begin(), steps_.end(), [](const Step &a, const Step &b) { return a.at < b.at; });
	return *this;
}

void FixedSource::tick(double dt) {
	time_ += dt;
	for (auto it = skips_.begin(); it != skips_.end();) {
		if (it->at <= time_) {
			skew_ += it->by;
			it = skips_.erase(it);
		} else
			++it;
	}
	for (const Step &step : steps_)
		if (step.at <= time_)
			current_ = step.snapshot;
}

uint64_t FixedSource::submit(Request request) {
	const uint64_t id = next_id_++;
	if (responder_) {
		if (std::optional<Answer> answer = responder_(request)) {
			ActionResult result;
			result.id = id;
			result.request = request;
			result.reply = std::move(answer->reply);
			result.finished_ms = static_cast<int64_t>(time_ * 1000.0);
			due_.push_back({time_ + answer->delay, std::move(result)});
		}
	}
	submitted.push_back(std::move(request));
	return id;
}

std::vector<ActionResult> FixedSource::take_results() {
	std::vector<ActionResult> out;
	for (auto it = due_.begin(); it != due_.end();) {
		if (it->at <= time_) {
			out.push_back(std::move(it->result));
			it = due_.erase(it);
		} else
			++it;
	}
	return out;
}

} // namespace dm
