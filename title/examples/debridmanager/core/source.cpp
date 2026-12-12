#include "source.hpp"

#include <algorithm>

namespace dm {

namespace {
TransportFactory loopback_factory() {
	return [](int port) -> std::unique_ptr<Transport> { return std::make_unique<LoopbackTransport>(port); };
}
} // namespace

WorkerSource::WorkerSource() : worker_(net_, clock_, SupervisorConfig(), loopback_factory()) {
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
	for (const Step &step : steps_)
		if (step.at <= time_)
			current_ = step.snapshot;
}

uint64_t FixedSource::submit(Request request) {
	submitted.push_back(std::move(request));
	return next_id_++;
}

} // namespace dm
