// Routes the answers of the Worker's request queue to whoever asked.
//
// DataSource::take_results() hands every finished request out once, to one caller. With several sections
// asking for things, that caller must be one place: the ResultRouter. A section submits through it with a
// handler; the shell calls pump() once a frame, and each answer reaches the handler of the request it
// belongs to, on the UI thread. An answer nobody registered for is dropped. A handler that finds its request
// out of date (an older search, a section that was left) simply ignores the answer: the id it was given tells
// it which request that was.
#pragma once

#include "source.hpp"

#include <functional>
#include <map>
#include <utility>

namespace dm {

class ResultRouter {
public:
	using Handler = std::function<void(const ActionResult &)>;

	explicit ResultRouter(DataSource &source) : source_(source) {}

	DataSource &source() { return source_; }

	// Queues the request; the handler runs from pump() when its answer is in. Returns the request's id.
	uint64_t submit(Request request, Handler handler) {
		const uint64_t id = source_.submit(std::move(request));
		handlers_[id] = std::move(handler);
		return id;
	}

	// Once a frame. A handler may submit more requests.
	void pump() {
		for (ActionResult &result : source_.take_results()) {
			auto it = handlers_.find(result.id);
			if (it == handlers_.end())
				continue;
			Handler handler = std::move(it->second);
			handlers_.erase(it);
			if (handler)
				handler(result);
		}
	}

	// Requests whose answer has not arrived
	size_t pending() const { return handlers_.size(); }

private:
	DataSource &source_;
	std::map<uint64_t, Handler> handlers_;
};

} // namespace dm
