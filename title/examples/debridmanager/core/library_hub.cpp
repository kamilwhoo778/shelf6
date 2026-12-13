#include "library_hub.hpp"

#include "accounts.hpp"
#include "http.hpp"

#include <algorithm>

namespace dm {

using lib::Entry;
using lib::Provider;
using lib::Source;

LibraryHub::LibraryHub(ResultRouter &router, ToastQueue &toasts) : router_(router), toasts_(toasts) {
	for (int i = 0; i < 7; i++)
		lists_.emplace_back(static_cast<Source>(i));
}

// ---------- the service's status ----------

void LibraryHub::update(const Snapshot &snapshot) {
	status_known_ = snapshot.status.has();
	if (status_known_)
		folder_ = snapshot.status.value.str("default_folder");
	for (int i = 0; i < lib::kProviderCount; i++) {
		const Provider p = static_cast<Provider>(i);
		const bool logged = provider_signed_in(snapshot, lib::section_of(p));
		sign_in_available_[i] = !status_known_ || snapshot.status.value["providers"][lib::provider_id(p)].flag("sign_in_available", true);
		// signing out drops what was loaded: the next sign-in starts from nothing (web: logout clears the lists)
		if (signed_in_[i] && !logged && status_known_)
			clear(p);
		signed_in_[i] = logged;
	}
}

void LibraryHub::clear(Provider p) {
	for (Source s : lib::sources_of(p)) {
		lib::SourceList &l = list(s);
		const uint32_t version = l.version;
		l = lib::SourceList(s);
		l.version = version + 1; // an answer still on its way belongs to the old sign-in
	}
	epoch_++;
	if (p == Provider::Premiumize) {
		groups_.clear();
		group_order_.clear();
	}
	if (p == Provider::RealDebrid)
		rd_info_.clear();
	changed();
}

void LibraryHub::load_settings() {
	if (settings_asked_)
		return;
	settings_asked_ = true;
	router_.submit(api::settings(), [this](const ActionResult &r) {
		if (r.reply.ok)
			month_first_ = r.reply.json.integer("date_order") == 1;
	});
}

// ---------- loading ----------

void LibraryHub::load(Source s, bool fresh, bool more) {
	std::optional<Request> request = list(s).begin(fresh, more);
	if (!request)
		return;
	changed();
	submit(s, std::move(*request));
}

void LibraryHub::submit(Source s, Request request) {
	const uint32_t version = list(s).version;
	router_.submit(std::move(request), [this, s, version](const ActionResult &r) {
		lib::SourceList &l = list(s);
		if (!l.finish(version, r.reply))
			return;
		if (l.retrying()) {
			// the page was more than the title reads (a page of big packs): the same page again, smaller
			log_line(std::string("library: ") + lib::source_key(s) + " answer too large, asking for " + std::to_string(l.page_asked()) +
			         " items a page");
			if (std::optional<Request> again = l.retry())
				submit(s, std::move(*again));
			return;
		}
		changed();
		finished(s);
		next_page(s);
	});
}

// The page that arrived was the latest one asked for: when the source has more, ask for the next straight away. A
// failed page (error set) ends the chain; so does a source that is complete, and the bound.
void LibraryHub::next_page(Source s) {
	lib::SourceList &l = list(s);
	if (l.loading || l.complete || !l.error.empty() || !l.loaded || l.capped)
		return;
	if (l.items.size() >= lib::kMaxItems) {
		l.capped = true;
		log_line(std::string("library: ") + lib::source_key(s) + " stopped at " + std::to_string(l.pages) + " pages (" +
		         std::to_string(l.items.size()) + " items), more are left");
		changed();
		return;
	}
	load(s, false, true);
}

void LibraryHub::finished(Source s) {
	if (s == Source::PmCloud || s == Source::PmTransfers)
		start_groups();
}

void LibraryHub::ensure(Provider p) {
	if (!signed_in(p))
		return;
	load_settings();
	for (Source s : lib::sources_of(p))
		load(s, false, false);
}

void LibraryHub::refresh(Provider p) {
	if (p == Provider::RealDebrid) {
		rd_info_.clear();
		epoch_++;
	}
	if (p == Provider::Premiumize) {
		epoch_++; // web: resetPmGroups
		groups_.clear();
		group_order_.clear();
	}
	for (Source s : lib::sources_of(p)) {
		const lib::SourceList &l = list(s);
		// a source that stopped on a failed page goes on from there (what it holds is kept); any other starts over,
		// whether it is done or still paging: the answer of a page in flight is dropped
		const bool stopped = l.started && l.loaded && !l.loading && !l.complete && !l.error.empty();
		load(s, !stopped, stopped);
	}
}

void LibraryHub::retry(Provider, Source s) {
	const lib::SourceList &l = list(s);
	// the page that failed again; the first one fresh (the service's cache is bypassed)
	load(s, !l.loaded, l.loaded);
}

void LibraryHub::reload_files() {
	epoch_++;
	groups_.clear();
	group_order_.clear();
	changed();
	start_groups();
}

// ---------- Premiumize groups ----------

void LibraryHub::start_groups() {
	for (Source s : {Source::PmCloud, Source::PmTransfers})
		for (const Entry &e : list(s).items) {
			if (!e.group || e.target.empty() || (s == Source::PmTransfers && !e.ready))
				continue;
			if (groups_.count(e.target))
				continue;
			groups_.emplace(e.target, std::make_unique<Group>(e.target));
			group_order_.push_back(e.target);
		}
	pump_groups();
}

void LibraryHub::pump_groups() {
	while (reads_ < kMaxReads) {
		bool started = false;
		for (const std::string &id : group_order_) {
			auto it = groups_.find(id);
			if (it == groups_.end() || it->second->collector.state() != lib::GroupCollector::State::Working)
				continue;
			std::string folder;
			if (it->second->collector.next(folder)) {
				reads_++;
				const uint32_t epoch = epoch_;
				router_.submit(api::pm_folder(folder), [this, id, epoch](const ActionResult &r) {
					reads_--;
					auto g = groups_.find(id);
					if (epoch == epoch_ && g != groups_.end()) {
						if (r.reply.ok)
							g->second->collector.accept(r.reply.json);
						else
							g->second->collector.fail(r.reply.error);
						if (g->second->collector.state() != lib::GroupCollector::State::Working)
							apply_group(id);
					}
					pump_groups();
				});
				started = true;
				break;
			}
			// no read to make: the group ended (or failed on a limit)
			if (it->second->collector.state() != lib::GroupCollector::State::Working)
				apply_group(id);
		}
		if (!started)
			break;
	}
}

void LibraryHub::apply_group(const std::string &id) {
	auto it = groups_.find(id);
	if (it == groups_.end())
		return;
	const lib::GroupCollector &c = it->second->collector;
	if (c.state() == lib::GroupCollector::State::Done) {
		for (Source s : {Source::PmCloud, Source::PmTransfers})
			for (Entry &e : list(s).items)
				if (e.group && e.target == id) {
					e.files = c.info().files;
					e.has_files = true;
					e.size = c.info().total;
				}
	}
	changed();
}

const lib::GroupInfo *LibraryHub::group(const std::string &id) const {
	auto it = groups_.find(id);
	if (it == groups_.end() || it->second->collector.state() != lib::GroupCollector::State::Done)
		return nullptr;
	return &it->second->collector.info();
}

LibraryHub::Files LibraryHub::files_state(const Entry &e) const {
	Files f;
	if (!e.group)
		return f;
	auto it = groups_.find(e.target);
	if (it == groups_.end()) {
		f.loading = e.has_files ? false : true;
		return f;
	}
	switch (it->second->collector.state()) {
	case lib::GroupCollector::State::Working: f.loading = true; break;
	case lib::GroupCollector::State::Failed: f.error = it->second->collector.error(); break;
	default: break;
	}
	return f;
}

// ---------- the library ----------

const Entry *LibraryHub::find(const std::string &key) const {
	// the details panel asks every frame: with thousands of entries that must not be a walk through all of them
	if (index_revision_ != revision_) {
		index_.clear();
		for (size_t s = 0; s < lists_.size(); s++)
			for (size_t i = 0; i < lists_[s].items.size(); i++)
				index_.emplace(lists_[s].items[i].key, std::make_pair(s, i));   // the first of a key, as a walk finds it
		index_revision_ = revision_;
	}
	auto it = index_.find(key);
	if (it == index_.end())
		return nullptr;
	const std::vector<Entry> &items = lists_[it->second.first].items;
	return it->second.second < items.size() && items[it->second.second].key == key ? &items[it->second.second] : nullptr;
}

const LibraryHub::Listing &LibraryHub::listing(Provider current, bool all, const std::string &query, lib::Sort sort, const lib::QuickSet &quick) const {
	Cache &c = cache_;
	if (c.revision == revision_ && c.provider == current && c.all == all && c.query == query && c.sort == sort && c.quick == quick.mask())
		return c.listing;
	Listing out;
	out.revision = revision_;
	std::vector<Provider> scope;
	if (all) {
		for (int i = 0; i < lib::kProviderCount; i++)
			if (signed_in_[i])
				scope.push_back(static_cast<Provider>(i));
	} else
		scope.push_back(current);

	std::vector<const Entry *> pool;
	bool has_premiumize = false;
	for (Provider p : scope) {
		for (Source s : lib::sources_of(p)) {
			const lib::SourceList &l = list(s);
			if (l.loading)
				out.loading = true;
			if (!l.loaded || !l.complete || !l.error.empty())
				out.partial = true;
			if (!l.loading && !l.error.empty())
				out.failures.push_back({p, s, l.error});
			out.fetched += l.items.size();
			if (l.capped)
				out.capped = true;
			else if (l.started && !l.complete && l.error.empty())
				out.fetching = true;
		}
		if (p == Provider::Premiumize) {
			has_premiumize = true;
			for (const Entry *e : lib::merge_premiumize(list(Source::PmCloud).items, list(Source::PmTransfers).items, *this))
				pool.push_back(e);
		} else {
			for (Source s : lib::sources_of(p))
				for (const Entry &e : list(s).items)
					pool.push_back(&e);
		}
	}
	pool.erase(std::remove_if(pool.begin(), pool.end(), [](const Entry *e) { return !lib::library_ready(*e); }), pool.end());
	out.loaded = pool.size();
	for (const Entry *e : pool)
		if (lib::matches(*e, query, quick))
			out.rows.push_back(e);
	lib::sort_entries(out.rows, sort);

	if (has_premiumize)
		for (const auto &g : groups_) {
			if (g.second->collector.state() == lib::GroupCollector::State::Working)
				out.files_pending++;
			else if (g.second->collector.state() == lib::GroupCollector::State::Failed)
				out.files_failed = true;
		}

	const bool searching = !query.empty() || quick.any();
	if (out.loading && out.rows.empty() && out.loaded == 0)
		out.status = "Loading your library...";
	else if (!out.rows.empty()) {
		const std::string n = std::to_string(out.rows.size());
		if (quick.any())  // "N of M entries": M is what is loaded in scope, before the search and the filters
			out.status = n + " of " + std::to_string(out.loaded) + (out.loaded == 1 ? " entry" : " entries");
		else
			out.status = n + (searching ? (out.rows.size() == 1 ? " matching entry" : " matching entries") : (out.rows.size() == 1 ? " entry" : " entries"));
		if (out.partial)
			out.status += searching ? " in what is loaded so far" : " loaded so far";
	} else
		out.status = searching ? (out.fetching ? "No matches so far." : out.partial ? "No matches in what is loaded so far." : "Nothing matches.")
		                       : (out.fetching ? "Nothing ready so far." : out.partial ? "Nothing ready in what is loaded so far." : "Nothing here yet.");
	if (out.files_pending > 0)
		out.status += ". Loading files for " + std::to_string(out.files_pending) + (out.files_pending == 1 ? " item" : " items");

	c.revision = revision_;
	c.provider = current;
	c.all = all;
	c.query = query;
	c.sort = sort;
	c.quick = quick.mask();
	c.listing = std::move(out);
	return c.listing;
}

// ---------- details ----------

void LibraryHub::load_inventory(const Entry &e, bool retry) {
	if (e.source == Source::RdTorrents) {
		RdInfo &info = rd_info_[e.id];
		if (info.loading || (info.have && !retry))
			return;
		info.loading = true;
		info.error.clear();
		const std::string id = e.id;
		const uint32_t epoch = epoch_;
		router_.submit(api::rd_info(id), [this, id, epoch](const ActionResult &r) {
			if (epoch != epoch_)
				return;
			RdInfo &i = rd_info_[id];
			i.loading = false;
			if (r.reply.ok) {
				i.inventory = lib::inventory_from_rd_info(r.reply.json);
				i.have = true;
			} else
				i.error = r.reply.error;
			changed();
		});
		changed();
	} else if (e.group) {
		if (retry && groups_.count(e.target)) {
			groups_.erase(e.target);
			group_order_.erase(std::remove(group_order_.begin(), group_order_.end(), e.target), group_order_.end());
		}
		if (!groups_.count(e.target)) {
			groups_.emplace(e.target, std::make_unique<Group>(e.target));
			group_order_.push_back(e.target);
			changed();
		}
		pump_groups();
	}
}

lib::Inventory LibraryHub::inventory(const Entry &e) const {
	if (e.source == Source::RdTorrents) {
		auto it = rd_info_.find(e.id);
		lib::Inventory inv;
		if (it == rd_info_.end())
			return inv;
		if (it->second.have)
			return it->second.inventory;
		inv.loading = it->second.loading;
		inv.error = it->second.error;
		return inv;
	}
	if (e.group) {
		lib::Inventory inv;
		auto it = groups_.find(e.target);
		if (it == groups_.end()) {
			inv.loading = true;
			return inv;
		}
		switch (it->second->collector.state()) {
		case lib::GroupCollector::State::Done: return lib::inventory_from_group(it->second->collector.info());
		case lib::GroupCollector::State::Failed: inv.error = it->second->collector.error(); return inv;
		default: inv.loading = true; return inv;
		}
	}
	return lib::inventory_of(e);
}

// ---------- doing ----------

void LibraryHub::start(const lib::Plan &plan, const std::string &folder) {
	if (!plan.ok) {
		toasts_.push(plan.why.empty() ? "That cannot be done right now." : plan.why, ToastKind::Warning, 6.0f);
		return;
	}
	if (plan.kind == lib::Plan::Kind::Install) {
		installs_++;
		const std::string name = plan.title;
		toasts_.push("Sending " + name + " to the PS5 installer...", ToastKind::Info);
		router_.submit(api::install(plan.install), [this, name](const ActionResult &r) {
			installs_--;
			if (r.reply.ok)
				toasts_.push("Installing " + name + " on the PS5. Progress shows in Downloads.", ToastKind::Success, 6.0f);
			else
				toasts_.push("Not started: " + r.reply.error, ToastKind::Error, 8.0f);
			router_.source().refresh();
		});
		return;
	}
	auto run = std::make_shared<Run>(plan.jobs, folder.empty() ? folder_ : folder, plan.title);
	runs_.push_back(run);
	const int n = run->queue.total();
	toasts_.push(n == 1 ? "Adding " + plan.title + " to the queue..." : "Adding " + std::to_string(n) + " downloads to the queue...", ToastKind::Info);
	pump_run(run);
}

void LibraryHub::pump_run(const std::shared_ptr<Run> &run) {
	if (std::optional<Request> request = run->queue.next()) {
		router_.submit(std::move(*request), [this, run](const ActionResult &r) {
			run->queue.accept(r.reply);
			pump_run(run);
		});
		return;
	}
	if (!run->queue.done())
		return; // an answer is on its way
	runs_.erase(std::remove(runs_.begin(), runs_.end(), run), runs_.end());
	const lib::QueueRun &q = run->queue;
	if (q.blocked()) {
		// not an error: the folder is full, and the rest can go to another drive. Ask where.
		offers_.push_back({q.rest(), q.offer(), run->title});
		toasts_.push(q.queued() > 0 ? q.message() : "Not enough space for " + run->title + ". Choose where it goes.", ToastKind::Warning, 6.0f);
	} else {
		toasts_.push(q.message(), q.succeeded() ? ToastKind::Success : q.partial() ? ToastKind::Warning : ToastKind::Error, q.succeeded() ? 5.0f : 8.0f);
	}
	router_.source().refresh();
}

const std::string &LibraryHub::space_offer_title() const {
	static const std::string none;
	return offers_.empty() ? none : offers_.front().title;
}

void LibraryHub::queue_rest(const std::string &folder) {
	if (offers_.empty())
		return;
	Offer offer = std::move(offers_.front());
	offers_.pop_front();
	auto run = std::make_shared<Run>(std::move(offer.rest), folder, offer.title);
	runs_.push_back(run);
	toasts_.push("Adding " + offer.title + " to " + drive_label(folder) + "...", ToastKind::Info);
	pump_run(run);
}

void LibraryHub::choose_space(size_t index) {
	if (!offers_.empty() && index < offers_.front().offer.choices.size())
		queue_rest(offers_.front().offer.choices[index].folder);
}

void LibraryHub::choose_space_folder(const std::string &folder) {
	if (!folder.empty())
		queue_rest(folder);
}

void LibraryHub::dismiss_space() {
	if (offers_.empty())
		return;
	toasts_.push("Not queued: " + offers_.front().title + " (no room where it was going).", ToastKind::Info);
	offers_.pop_front();
}

} // namespace dm
