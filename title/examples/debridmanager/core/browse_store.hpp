#pragma once

#include "browse.hpp"
#include "preferences.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <sys/stat.h>
#include <future>

namespace dm::browse {

// Keep the original URL as the disk key so existing covers survive the
// size change. The PlayStation image service otherwise sends 2160px originals.
inline std::string poster_request(const std::string &url) {
	if (url.starts_with("https://image.api.playstation.com/") && url.find_first_of("?#") == url.npos &&
	    url.size() + sizeof("?w=600&h=900") - 1 <= 512) return url + "?w=600&h=900";
	return url;
}

inline bool cover_dimensions(int w, int h) {
	return w > 0 && h > 0 && w <= 3072 && h <= 3072 && int64_t(w) * h <= 4194304;
}

inline std::string poster_path(const std::string &dir, const std::string &id) {
	if (!id.starts_with("https://")) return dir + "/covers/" + id + ".jpg";
	// A fixed-size disk key, independent of the host's filename and query.
	uint64_t key = 14695981039346656037ull;
	for (unsigned char ch : id) key = (key ^ ch) * 1099511628211ull;
	return dir + "/covers/gfs-" + std::to_string(key) + ".img";
}

// This pass runs with CSV parsing on the loader thread. Only complete, atomically published
// images count, never a partial .tmp. Artwork on disk is independent of the current filters.
inline std::set<std::string> missing_posters(const Catalog &rows, const std::string &dir) {
	std::set<std::string> ids;
	for (const auto &row : rows)
		if (!row.cover.empty()) ids.insert(row.cover);
	for (auto it = ids.begin(); it != ids.end();) {
		struct stat st{};
		if (stat(poster_path(dir, *it).c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (4 << 20))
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
	void include(const std::string &id) {
		if (pending_.insert(id).second) ++total_;
	}
	bool pending(const std::string &id) const { return pending_.contains(id); }
	size_t total() const { return total_; }
	size_t remaining() const { return pending_.size(); }
	size_t failed() const { return failed_; }

	template<class Priority, class Fetch>
	void step(bool connected, Priority visible, Fetch fetch, bool background = true) {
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
				if (!background) continue;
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
	size_t torrents = 0;
	std::set<std::string> missing;
	std::map<std::string, int> hosted_posters;
	std::string error;
};

// Each feed has its own last good copy. An old service, failed request or
// invalid response for one feed must not discard the other feed.
inline Catalog load_feed(const std::string &dir, int port, bool refresh, bool gfs, std::string &error) {
	const auto path = dir + (gfs ? "/gfs.csv" : "/igdb.csv");
	if (refresh) {
		auto response = http_request(port, "POST", gfs ? "/api/browse/gfs" : "/api/browse/catalog", {},
		                             HttpOptions{kConnectTimeoutMs, 50000, kMaxCatalogBytes});
		if (response.ok()) {
			auto rows = parse_csv(response.body, gfs);
			if (!rows.empty()) {
				if (!write_file_atomic(path, response.body, false).empty())
					error = gfs ? "Could not save GFS." : "Could not save IGDB.";
				return rows;
			}
		}
		error = response.status == 404 ? "Update the background service for Browse." :
		        response.status == 413 || response.too_large ? gfs ? "The GFS catalog is too large." : "The IGDB catalog is too large." :
		        gfs ? "GFS refresh failed." : "IGDB refresh failed.";
	}
	std::string csv;
	if (!read_whole_file(path, csv, kMaxCatalogBytes)) return {};
	return parse_csv(csv, gfs);
}

inline Loaded load(const std::string &dir, int port, bool refresh) {
	Loaded out;
	std::string gfs_error;
	auto links = std::async(std::launch::async, [&] { return load_feed(dir, port, refresh, true, gfs_error); });
	out.rows = load_feed(dir, port, refresh, false, out.error);
	out.torrents = out.rows.size();
	append_gfs(out.rows, links.get());
	if (!gfs_error.empty() && out.error != gfs_error) {
		if (!out.error.empty()) out.error += " ";
		out.error += gfs_error;
	}
	out.missing = missing_posters(out.rows, dir);
	for (const auto &row : out.rows)
		if (row.gfs() && row.cover.starts_with("https://") && out.missing.contains(row.cover))
			out.hosted_posters[row.cover] |= row.supported;
	for (const auto &[id, mask] : out.hosted_posters) out.missing.erase(id);
	if (out.rows.empty() && out.error.empty()) out.error = "No saved catalog. Press Refresh to download it.";
	return out;
}

inline constexpr size_t kCheckBatch = 1000;
inline constexpr size_t kLegacyCheckBatch = 100;

// Retry transient failures at the same offset. Avoid penalizing later
// batches for a single timeout, and never retry a refusal or rate limit.
struct CacheRetry {
	unsigned attempts = 0;
	size_t limit = kCheckBatch;
	bool schedule(int status, size_t count) {
		if (status == 400 && count > kLegacyCheckBatch) {
			limit = kLegacyCheckBatch;
			return true;
		}
		if (attempts >= 2 || !(status == 0 || status == 200 || status == 408 || status >= 500)) return false;
		++attempts;
		limit = std::min(limit, std::max(kLegacyCheckBatch, count / 2));
		return true;
	}
};

// One independent background request per provider. A changed account or catalog invalidates an
// outstanding batch without waiting for the old socket on the render thread.
class Checks {
public:
	explicit Checks(int provider) : provider_(provider) {}
	void reset(bool enabled) {
		++generation_;
		enabled_ = enabled;
		next_ = verified_ = 0;
		retry_ = {};
		failure_.clear();
		after_ = 0;
	}
	bool failed() const { return !failure_.empty(); }
	bool busy(size_t total) const { return enabled_ && next_ < total; }
	size_t done() const { return verified_; }
	std::string progress(size_t total) const {
		if (!enabled_ && !failed()) return {};
		std::string name = provider_ == torbox ? "TB " : "PM ";
		if (failed()) return name + failure_;
		return name + (retry_.attempts ? "retry " : "") + std::to_string(done()) + "/" + std::to_string(total);
	}

	bool step(Catalog &catalog, int port, size_t torrents, const std::string &dir = {}) {
		using namespace std::chrono;
		bool changed = false;
		if (request_.valid()) {
			if (request_.wait_for(seconds(0)) != std::future_status::ready) return false;
			auto reply = request_.get();
			if (sent_ == generation_) {
				if (apply_batch(catalog, provider_, next_, count_, reply.hits)) {
					verified_ += count_;
					changed = true;
				} else if (retry_.schedule(reply.status, count_)) {
					after_ = steady_ms() + 500 * retry_.attempts;
					return false;
				} else {
					failure_ = reply.status == 0 ? "connection failed" : reply.status == 200 ? "invalid reply" :
					           "HTTP " + std::to_string(reply.status);
					if (reply.status == 401 || reply.status == 403 || reply.status == 429 || reply.status == 404)
						enabled_ = false;
				}
				retry_.attempts = 0;
				next_ += count_;
			}
		}
		if (busy(torrents) && port > 0 && steady_ms() >= after_) {
			count_ = std::min(retry_.limit, torrents - next_);
			std::string hashes;
			hashes.reserve(count_ * 40);
			for (size_t j = 0; j < count_; ++j) hashes += catalog[next_ + j].hash;
			sent_ = generation_;
			const std::string provider = provider_ == torbox ? "torbox" : "premiumize";
			after_ = steady_ms() + (provider_ == torbox ? 250 : 150);
			request_ = std::async(std::launch::async, [port, provider, dir, offset = next_, attempt = retry_.attempts, hashes = std::move(hashes)] {
				const auto start = steady_ms();
				const auto path = "/api/browse/check?" + provider;
				auto r = http_request(port, "POST", path, hashes, HttpOptions{kConnectTimeoutMs, 38000, 8u << 20});
				Answer a;
				a.status = r.status;
				if (r.ok()) {
					auto doc = json::parse(r.body);
					if (doc.ok) a.hits = std::move(doc.value);
				}
				const auto count = hashes.size() / 40;
				const auto line = path + " offset=" + std::to_string(offset) + " count=" + std::to_string(count) +
				    " HTTP=" + std::to_string(r.status) + " rows=" + std::to_string(a.hits.size()) +
				    " valid=" + std::to_string(valid_batch(a.hits, count)) + " ms=" + std::to_string(steady_ms() - start);
				log_line(line);
				// stderr is transient on console. Keep only the latest pass, no URLs, hashes or filenames.
				if (!dir.empty()) {
					const auto file = dir + "/cache-" + provider + ".log";
					if (auto *f = std::fopen(file.c_str(), offset || attempt ? "a" : "w")) {
						std::fprintf(f, "%s\n", line.c_str());
						std::fclose(f);
					}
				}
				return a;
			});
		}
		return changed;
	}

private:
	struct Answer { json::Value hits; int status = 0; };
	int provider_;
	bool enabled_ = false;
	std::string failure_;
	CacheRetry retry_;
	size_t next_ = 0, count_ = 0, verified_ = 0;
	unsigned generation_ = 0, sent_ = 0;
	int64_t after_ = 0;
	std::future<Answer> request_;
};

} // namespace dm::browse
