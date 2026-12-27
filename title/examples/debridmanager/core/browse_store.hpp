#pragma once

#include "browse.hpp"
#include "preferences.hpp"
#include <array>
#include <chrono>
#include <sys/stat.h>
#include <future>

namespace dm::browse {

inline std::string poster_path(const std::string &dir, const std::string &id) {
	return dir + "/covers/" + id + ".jpg";
}

// This pass runs with CSV parsing on the loader thread. Only complete, atomically published
// JPEGs count, never a partial .tmp. Artwork on disk is independent of the current filters.
inline std::set<std::string> missing_posters(const Catalog &rows, const std::string &dir) {
	std::set<std::string> ids;
	for (const auto &row : rows)
		if (!row.cover.empty()) ids.insert(row.cover);
	for (auto it = ids.begin(); it != ids.end();) {
		struct stat st{};
		if (stat(poster_path(dir, *it).c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (1 << 20))
			it = ids.erase(it);
		else
			++it;
	}
	return ids;
}

// Only the frame thread touches the queue. Workers own copies of their arguments and return
// no pixel data, so walking the entire catalog has a constant memory cost for decoded images.
class Posters {
public:
	void reset(std::set<std::string> missing) {
		pending_ = std::move(missing);
		total_ = pending_.size();
		failed_ = 0;
		// In-flight writes finish normally. An overlapping refresh can still use their result.
	}
	bool pending(const std::string &id) const { return pending_.contains(id); }
	size_t total() const { return total_; }
	size_t remaining() const { return pending_.size(); }
	size_t failed() const { return failed_; }

	template<class Priority, class Fetch>
	void step(bool connected, Priority visible, Fetch fetch) {
		for (auto &job : jobs_) {
			if (job.result.valid()) {
				if (job.result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
				const bool ok = job.result.get();
				if (pending_.erase(job.id) && !ok) ++failed_;
				job.id.clear();
			}
			if (!connected || pending_.empty()) continue;
			auto eligible = [&](const std::string &id) {
				return pending(id) && jobs_[0].id != id && jobs_[1].id != id;
			};
			job.id = visible(eligible);
			if (job.id.empty()) {
				auto it = std::find_if(pending_.begin(), pending_.end(), eligible);
				if (it == pending_.end()) continue;
				job.id = *it;
			}
			job.result = std::async(std::launch::async, fetch, job.id);
		}
	}

private:
	struct Job { std::string id; std::future<bool> result; };
	std::array<Job, 2> jobs_;
	std::set<std::string> pending_;
	size_t total_ = 0, failed_ = 0;
};

struct Loaded {
	Catalog rows;
	std::set<std::string> missing;
	std::string error;
};

inline Loaded load(const std::string &dir, int port, bool refresh) {
	const auto path = dir + "/igdb.csv";
	Loaded out;
	std::string csv;
	if (refresh) {
		auto response = post_form(port, "/api/browse/catalog", {}, 50000);
		if (response.ok()) out.rows = parse(response.body);
		if (!out.rows.empty()) {
			if (!write_file_atomic(path, response.body, false).empty())
				out.error = "Catalog loaded, but could not be saved.";
			out.missing = missing_posters(out.rows, dir);
			return out;
		}
		out.error = response.status == 404 ? "Update the background service to use Browse." :
		            response.ok() ? "Invalid catalog. The saved copy was kept." : "Catalog unavailable. Press Refresh to retry.";
	}
	if (read_whole_file(path, csv, kMaxBodyBytes)) out.rows = parse(csv);
	out.missing = missing_posters(out.rows, dir);
	if (out.rows.empty() && out.error.empty()) out.error = "No saved catalog. Press Refresh to download it.";
	return out;
}

inline constexpr size_t kCheckBatch = 1000;
inline constexpr size_t kLegacyCheckBatch = 100;

// One independent background request per provider. A changed account or catalog invalidates an
// outstanding batch without waiting for the old socket on the render thread.
class Checks {
public:
	explicit Checks(int provider) : provider_(provider) {}
	void reset(bool enabled) {
		++generation_;
		enabled_ = enabled;
		next_ = 0;
		limit_ = kCheckBatch;
		failed_ = false;
		after_ = 0;
	}
	bool failed() const { return failed_; }
	bool busy(size_t total) const { return enabled_ && next_ < total; }
	size_t done() const { return next_; }

	bool step(Catalog &catalog, int port) {
		using namespace std::chrono;
		bool changed = false;
		if (request_.valid()) {
			if (request_.wait_for(seconds(0)) != std::future_status::ready) return false;
			auto reply = request_.get();
			if (sent_ == generation_) {
				// An older service can still be running during an upgrade. Retry the
				// same offset at its old limit only if it rejects the larger request.
				if (reply.status == 400 && count_ > kLegacyCheckBatch) {
					limit_ = kLegacyCheckBatch;
					return false;
				}
				if (!apply_batch(catalog, provider_, next_, count_, reply.hits)) {
					failed_ = true;
					if (reply.status == 401 || reply.status == 403 || reply.status == 429 || reply.status == 404)
						enabled_ = false;
				}
				next_ += count_;
				changed = true;
			}
		}
		if (busy(catalog.size()) && port > 0 && steady_ms() >= after_) {
			count_ = std::min(limit_, catalog.size() - next_);
			std::string hashes;
			hashes.reserve(count_ * 40);
			for (size_t j = 0; j < count_; ++j) hashes += catalog[next_ + j].hash;
			sent_ = generation_;
			const std::string path = std::string("/api/browse/check?") + (provider_ == torbox ? "torbox" : "premiumize");
			after_ = steady_ms() + (provider_ == torbox ? 250 : 150);
			request_ = std::async(std::launch::async, [port, path, hashes = std::move(hashes)] {
				const auto start = steady_ms();
				// Four escaped 255-byte preview names per release can exceed 1 MiB.
				auto r = http_request(port, "POST", path, hashes, HttpOptions{kConnectTimeoutMs, 38000, 8u << 20});
				Answer a;
				a.status = r.status;
				if (r.ok()) {
					auto doc = json::parse(r.body);
					if (doc.ok) a.hits = std::move(doc.value);
				}
				log_line(path + " " + std::to_string(hashes.size() / 40) + " hashes, HTTP " +
				         std::to_string(r.status) + " in " + std::to_string(steady_ms() - start) + " ms");
				return a;
			});
		}
		return changed;
	}

private:
	struct Answer { json::Value hits; int status = 0; };
	int provider_;
	bool enabled_ = false, failed_ = false;
	size_t next_ = 0, count_ = 0, limit_ = kCheckBatch;
	unsigned generation_ = 0, sent_ = 0;
	int64_t after_ = 0;
	std::future<Answer> request_;
};

} // namespace dm::browse
