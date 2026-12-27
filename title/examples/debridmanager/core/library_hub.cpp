#include "library_hub.hpp"

#include "accounts.hpp"
#include "http.hpp"

#include <algorithm>

namespace dm {

using lib::Entry;
using lib::Provider;
using lib::Source;

LibraryHub::LibraryHub(ResultRouter &router, ToastQueue &toasts) : router_(router), toasts_(toasts), clock_([this] { return router_.source().now_ms(); }) {
	for (int i = 0; i < lib::kSourceCount; i++) {
		lists_.emplace_back(static_cast<Source>(i));
		shadows_.emplace_back();
	}
}

// ---------- the service's status ----------

void LibraryHub::update(const Snapshot &snapshot) {
	// the service answers again after being gone (or restarted): what is on screen is looked at again, if it is old
	const bool connected = snapshot.connected();
	if (updated_ && connected && (!connected_ || snapshot.service_epoch != service_epoch_))
		back_ = true;
	updated_ = true;
	connected_ = connected;
	service_epoch_ = snapshot.service_epoch;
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
		// ... and so does signing in again after a refusal: it may be another account
		const bool refused = provider_refused(snapshot, lib::section_of(p));
		if (refused_[i] && logged && !refused)
			clear(p);
		refused_[i] = refused;
		signed_in_[i] = logged;
	}
	check_additions();
}

void LibraryHub::clear(Provider p) {
	++accounts_[static_cast<int>(p)];
	forget_refresh(p);
	{
		Fresh &f = fresh_[static_cast<int>(p)];
		const uint32_t attempt = f.attempt;
		f = Fresh();
		f.attempt = attempt + 1;
	}
	for (Source s : lib::sources_of(p)) {
		lib::SourceList &l = list(s);
		const uint32_t version = l.version;
		l = lib::SourceList(s);
		l.version = version + 1; // an answer still on its way belongs to the old sign-in
	}
	epoch_++;
	if (added_ && added_->provider == p)
		added_.reset();
	if (p == Provider::Premiumize) {
		groups_.clear();
		group_order_.clear();
	}
	if (p == Provider::RealDebrid)
		rd_info_.clear();
	if (p == Provider::AllDebrid)
		ad_info_.clear();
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
	// a load of this provider has begun: a refresh in flight is of no use, and the library is current again only when the load has ended
	forget_refresh(lib::source_provider(s));
	fresh_[static_cast<int>(lib::source_provider(s))].known = false;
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
		if (!r.reply.ok && r.reply.status == 401)
			router_.source().refresh();   // the sign-in may be refused: the status says so
		changed();
		finished(s);
		next_page(s);
		settle(lib::source_provider(s));   // that was the last page of the last source: the library is current as of now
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
	if (p == Provider::AllDebrid) {
		ad_info_.clear();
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

// ---------- staying current ----------

bool LibraryHub::settled(Provider p) const {
	for (Source s : lib::sources_of(p)) {
		const lib::SourceList &l = list(s);
		if (!l.started || !l.loaded || l.loading || !l.error.empty() || !(l.complete || l.capped))
			return false;
	}
	return true;
}

bool LibraryHub::busy(Provider p) const {
	if (fresh_[static_cast<int>(p)].pending > 0)
		return true;
	for (Source s : lib::sources_of(p))
		if (list(s).loading)
			return true;
	return false;
}

void LibraryHub::settle(Provider p) {
	Fresh &f = fresh_[static_cast<int>(p)];
	if (f.known || !settled(p))
		return;
	f.known = true;
	f.at = f.tried = clock_();   // a first load or a refresh by the user: nothing to say about what came in
	for (Source s : lib::sources_of(p)) {
		Part &pt = part_of(s);
		pt.full = f.at;   // the list was just read whole
		pt.whole_after = 0;
		pt.whole_wait = 0;
	}
}

void LibraryHub::forget_refresh(Provider p) {
	Fresh &f = fresh_[static_cast<int>(p)];
	f.attempt++;   // an answer of the refresh in flight finds another attempt and is dropped
	f.pending = 0;
	f.failed = false;
	f.news = 0;
	for (Source s : lib::sources_of(p)) {
		shadows_[static_cast<size_t>(s)].reset();
		shadow_generation_[static_cast<size_t>(s)]++;
		Part &pt = part_of(s);
		pt.light_ok = pt.whole_next = false;
	}
}

void LibraryHub::keep_fresh(const Screen &screen) {
	const int64_t now = clock_();
	const bool back = back_;
	back_ = false;
	for (int i = 0; i < lib::kProviderCount; i++) {
		const Provider p = static_cast<Provider>(i);
		Fresh &f = fresh_[i];
		const bool on = signed_in_[i] && screen.on[i];
		const bool selected = on && !f.shown;
		f.shown = on;
		if (!signed_in_[i])
			continue;
		settle(p);
		if (!f.known || !on || !connected_ || busy(p))
			continue;
		bool due = now - f.tried >= kTickMs;
		// selecting, entering and coming back ask when the list is old, but not again at once when the last try (a failed one does not make
		// the list any younger) was only just now
		if ((selected || screen.entered || back) && now - f.at >= kStaleMs && now - f.tried >= kStaleMs)
			due = true;
		if (due || (selected && f.added))
			start_refresh(p);
	}
}

void LibraryHub::left() {
	for (Fresh &f : fresh_)
		f.shown = false;
}

std::string LibraryHub::updated_text(Provider current, bool all) const {
	int64_t at = -1;
	for (int i = 0; i < lib::kProviderCount; i++) {
		if (all ? !signed_in_[i] : i != static_cast<int>(current))
			continue;
		const Fresh &f = fresh_[i];
		if (!f.known)
			continue;
		at = at < 0 ? f.at : std::min(at, f.at);
	}
	return at < 0 ? std::string() : lib::updated_text(std::max<int64_t>(0, clock_() - at));
}

void LibraryHub::start_refresh(Provider p) {
	Fresh &f = fresh_[static_cast<int>(p)];
	const int64_t now = clock_();
	f.tried = now;
	f.added = false;
	f.failed = false;
	f.news = 0;
	const uint32_t attempt = ++f.attempt;
	const std::vector<Source> sources = lib::sources_of(p);
	f.pending = static_cast<int>(sources.size());   // each source counts until all it has to do is done
	for (Source s : sources) {
		Part &pt = part_of(s);
		pt.light_ok = false;
		pt.whole_next = false;
		// each source decides for itself. The first page tells what is new only for a list that is newest first; such a source is also
		// read whole every 15 minutes (after its first page), which finds what was deleted. A source that is not is read whole now.
		if (list(s).ordered_newest_first()) {
			pt.whole_logged = false;
			pt.whole_next = now - pt.full >= kFullMs;
			start_light(p, s, attempt);
		} else {
			if (lib::newest_first(s) && !pt.whole_logged) {   // Premiumize is whole by nature; a source that should be in order and is not is worth a line
				pt.whole_logged = true;
				log_line(std::string("library: ") + lib::source_key(s) + " is not in date order (newest first): read whole at every refresh");
			}
			start_whole(p, s, attempt);
		}
	}
}

void LibraryHub::start_light(Provider p, Source s, uint32_t attempt) {
	std::optional<Request> request = list(s).light_begin(false);
	if (!request) {
		refresh_failed(p, s, "the list cannot be refreshed in part");
		source_done(p, attempt);
		return;
	}
	submit_light(p, s, attempt, false, std::move(*request));
}

void LibraryHub::submit_light(Provider p, Source s, uint32_t attempt, bool second, Request request) {
	const uint32_t version = list(s).version;
	router_.submit(std::move(request), [this, p, s, attempt, version, second](const ActionResult &r) {
		if (fresh_[static_cast<int>(p)].attempt != attempt)
			return;   // a load, a sign-out or a newer refresh took its place
		lib::SourceList &l = list(s);
		if (l.version != version) {
			source_done(p, attempt);   // the list was replaced under it: nothing to merge into
			return;
		}
		lib::Refreshed done;
		switch (l.light_finish(r.reply, second, done)) {
		case lib::LightStep::Again:
			if (std::optional<Request> again = l.light_retry(second)) {
				submit_light(p, s, attempt, second, std::move(*again));
				return;
			}
			refresh_failed(p, s, r.reply.error);
			source_done(p, attempt);   // nothing came of it, so no whole read follows
			return;
		case lib::LightStep::Failed:
			refresh_failed(p, s, r.reply.error);
			source_done(p, attempt);
			return;
		case lib::LightStep::Merged: {
			Fresh &f = fresh_[static_cast<int>(p)];
			part_of(s).light_ok = true;
			f.news += done.news;
			if (done.different()) {
				drop_stale_details(s, done);
				changed();
			}
			if (done.all_new && done.full_page) {
				// every row of the page was new: more may be behind it
				if (!second) {
					if (std::optional<Request> next = l.light_begin(true)) {
						submit_light(p, s, attempt, true, std::move(*next));
						return;
					}
				} else
					part_of(s).whole_next = true;   // no end to what is new within two pages: this source is read whole
			}
			break;
		}
		}
		light_done(p, s, attempt);
	});
}

void LibraryHub::light_done(Provider p, Source s, uint32_t attempt) {
	Part &pt = part_of(s);
	if (pt.whole_next) {
		pt.whole_next = false;
		start_whole(p, s, attempt);   // the first page has brought what is new already: this read is for what is gone, and for the rest
		return;
	}
	source_done(p, attempt);
}

void LibraryHub::start_whole(Provider p, Source s, uint32_t attempt) {
	Part &pt = part_of(s);
	if (clock_() < pt.whole_after) {
		// a whole read of it failed lately: not before the wait is over. A source that only this read could bring up to date is not current.
		if (!pt.light_ok)
			fresh_[static_cast<int>(p)].failed = true;
		source_done(p, attempt);
		return;
	}
	const size_t at = static_cast<size_t>(s);
	pt.page_retries = 0;
	shadows_[at] = std::make_unique<lib::SourceList>(s);
	shadows_[at]->bypass_cache = true;   // every page of it comes from the provider
	const uint32_t generation = ++shadow_generation_[at];
	std::optional<Request> request = shadows_[at]->begin(true, false);
	submit_whole(p, s, attempt, generation, std::move(*request));
}

void LibraryHub::submit_whole(Provider p, Source s, uint32_t attempt, uint32_t generation, Request request) {
	const size_t at = static_cast<size_t>(s);
	const uint32_t version = shadows_[at]->version;
	router_.submit(std::move(request), [this, p, s, attempt, generation, version](const ActionResult &r) {
		const size_t at = static_cast<size_t>(s);
		if (fresh_[static_cast<int>(p)].attempt != attempt || !shadows_[at] || shadow_generation_[at] != generation)
			return;
		lib::SourceList &sh = *shadows_[at];
		if (!sh.finish(version, r.reply)) {
			shadows_[at].reset();
			source_done(p, attempt);
			return;
		}
		if (sh.retrying()) {
			if (std::optional<Request> again = sh.retry())
				submit_whole(p, s, attempt, generation, std::move(*again));
			return;
		}
		if (!sh.error.empty()) {
			Part &pt = part_of(s);
			// a later page that fails is asked again at once (the pages before it are of the same moment); the first page, or a page that
			// keeps failing, ends the read: the list is kept, and the next whole read waits
			if (sh.pages > 0 && !sh.complete && pt.page_retries < kPageRetries) {
				pt.page_retries++;
				if (std::optional<Request> again = sh.begin(false, true)) {
					submit_whole(p, s, attempt, generation, std::move(*again));
					return;
				}
			}
			const std::string why = sh.error;
			shadows_[at].reset();
			whole_failed(p, s, why);
			source_done(p, attempt);
			return;
		}
		if (!sh.complete) {
			if (sh.items.size() >= lib::kMaxItems)
				sh.capped = true;   // the same bound as the first load: what is held is what a load of it would hold
			else if (std::optional<Request> next = sh.begin(false, true)) {
				submit_whole(p, s, attempt, generation, std::move(*next));
				return;
			}
		}
		adopt_whole(p, s);
		source_done(p, attempt);
	});
}

void LibraryHub::adopt_whole(Provider p, Source s) {
	const size_t at = static_cast<size_t>(s);
	Part &pt = part_of(s);
	pt.full = clock_();   // read whole: the 15 minutes count from here, and a failure that came before is forgotten
	pt.whole_after = 0;
	pt.whole_wait = 0;
	const lib::Refreshed r = list(s).adopt(std::move(*shadows_[at]));
	shadows_[at].reset();
	fresh_[static_cast<int>(p)].news += r.news;
	if (!r.different())
		return;
	if (r.added != 0 || r.removed != 0)   // a transfer's progress is not worth a line every two minutes
		log_line(std::string("library: ") + lib::source_key(s) + " read again in the background: " + std::to_string(r.added) + " new, " +
		         std::to_string(r.changed) + " changed, " + std::to_string(r.removed) + " gone");
	drop_stale_details(s, r);
	if (s == Source::PmCloud || s == Source::PmTransfers) {
		// what the groups were read for belongs on the entries that replaced the old ones; groups not read yet start now
		for (const std::string &id : group_order_)
			apply_group(id);
		finished(s);
	}
	changed();
}

void LibraryHub::drop_stale_details(Source s, const lib::Refreshed &r) {
	std::map<std::string, RdInfo> *infos = info_of(s);
	if (!infos)
		return;
	// a torrent that changed (its links appeared) has its file list read again when its details open
	for (const std::string &id : r.changed_ids) {
		auto it = infos->find(id);
		if (it != infos->end() && !it->second.loading)
			infos->erase(it);
	}
}

void LibraryHub::source_done(Provider p, uint32_t attempt) {
	Fresh &f = fresh_[static_cast<int>(p)];
	if (f.attempt != attempt || f.pending <= 0)
		return;
	if (--f.pending > 0)
		return;
	finish_refresh(p);
}

void LibraryHub::finish_refresh(Provider p) {
	Fresh &f = fresh_[static_cast<int>(p)];
	if (!f.failed)
		f.at = clock_();
	if (f.news > 0)
		toasts_.push(std::to_string(f.news) + " new in " + lib::provider_title(p), ToastKind::Info, 4.0f);
	f.news = 0;
}

// A light refresh, or the whole read of a source that has no first page to lean on, did not work: the library is not known current
void LibraryHub::refresh_failed(Provider p, Source s, const std::string &why) {
	fresh_[static_cast<int>(p)].failed = true;
	log_failure(p, s, std::string("refresh failed: ") + (why.empty() ? "no reason given" : why) + " (tried again at the next tick)");
}

// A whole read did not work: the list stays as it was, and the next one waits 2 minutes, then 4, 8 and at most 15. When the light refresh
// of the source worked, the library is current as far as what is new goes, and only the wait remembers the failure.
void LibraryHub::whole_failed(Provider p, Source s, const std::string &why) {
	Part &pt = part_of(s);
	pt.whole_wait = pt.whole_wait == 0 ? kTickMs : std::min(pt.whole_wait * 2, kFullMs);
	pt.whole_after = clock_() + pt.whole_wait;
	if (!pt.light_ok)
		fresh_[static_cast<int>(p)].failed = true;
	log_failure(p, s,
	            std::string("whole read failed: ") + (why.empty() ? "no reason given" : why) + " (asked again in " + std::to_string(pt.whole_wait / 60000) + " min)");
}

// One line per provider in ten minutes, whatever failed
void LibraryHub::log_failure(Provider p, Source s, const std::string &text) {
	Fresh &f = fresh_[static_cast<int>(p)];
	const int64_t now = clock_();
	if (f.logged >= 0 && now - f.logged < kLogEveryMs)
		return;
	f.logged = now;
	log_line(std::string("library: ") + lib::source_key(s) + " " + text);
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
		return added_ && added_->key == key ? &*added_ : nullptr;
	const std::vector<Entry> &items = lists_[it->second.first].items;
	return it->second.second < items.size() && items[it->second.second].key == key ? &items[it->second.second] : nullptr;
}

bool LibraryHub::current(const AddedCheck &check) const {
	return signed_in(check.provider) && !refused(check.provider) && check.service == service_epoch_ &&
	       check.account == accounts_[static_cast<int>(check.provider)];
}

void LibraryHub::add_result(Provider p, Request request, AddedHandler handler) {
	const auto account = accounts_[static_cast<int>(p)], service = service_epoch_;
	router_.submit(std::move(request), [this, p, account, service, finish = std::move(handler)](const ActionResult &r) {
		if (r.reply.ok) added(p);
		const auto id = r.reply.json.str("id");
		if (!r.reply.ok || !check_after_add(p) || id.empty() || !r.reply.json.flag("added") ||
		    r.reply.json.str("provider") != lib::provider_id(p)) {
			finish(r.reply);
			return;
		}
		checks_.push_back({p, id, clock_() + 3000, account, service, r.reply, finish});
	});
}

void LibraryHub::check_additions() {
	while (!checks_.empty() && checks_.front().due <= clock_()) {
		auto check = std::move(checks_.front());
		checks_.pop_front();
		if (!current(check) || !connected_) {
			check.finish(check.added);
			continue;
		}
		auto request = check.provider == Provider::RealDebrid ? api::rd_info(check.id) : api::ad_info(check.id);
		router_.submit(std::move(request), [this, check = std::move(check)](const ActionResult &r) {
			// A check can fail while the add has succeeded. Never tell the player to submit it again.
			if (current(check)) {
				added(check.provider);
				if (r.reply.ok && r.reply.json.str("id") == check.id && r.reply.json.str("status") == "downloaded") {
					check.finish(r.reply);
					return;
				}
			}
			check.finish(check.added);
		});
	}
}

std::string LibraryHub::open_hoster(Provider p, const std::string &key, const std::string &title,
                                    const std::string &link, const json::Value &reply) {
	if (!signed_in(p) || refused(p)) return {};
	auto item = lib::hoster_entry(p, key, title, link, reply);
	if (!item) return {};
	added_ = std::move(*item);
	return added_->key;
}

std::string LibraryHub::open_added(Provider p, const json::Value &reply) {
	if (check_after_add(p)) {
		auto item = lib::ready_transfer(p, reply);
		if (!item) return {};
		if (p == Provider::RealDebrid) {
			RdInfo info;
			info.inventory = lib::inventory_from_rd_info(reply);
			info.have = true;
			rd_info_[item->id] = std::move(info);
		}
		added_ = std::move(*item);
		return added_->key;
	}
	if (p != Provider::TorBox && p != Provider::Premiumize)
		return std::string();
	std::vector<Entry> items = lib::parse_rows(p == Provider::TorBox ? Source::Torrents : Source::PmTransfers, reply);
	if (items.empty() || !lib::library_ready(items.front()))
		return std::string();
	added_ = std::move(items.front());
	return added_->key;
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
	if (e.source == Source::RdTorrents || (e.source == Source::AdMagnets && !e.has_files)) {
		const Source source = e.source;
		RdInfo &info = (*info_of(source))[e.id];
		if (info.loading || (info.have && !retry))
			return;
		info.loading = true;
		info.error.clear();
		const std::string id = e.id;
		const uint32_t epoch = epoch_;
		router_.submit(source == Source::AdMagnets ? api::ad_files(id) : api::rd_info(id), [this, source, id, epoch](const ActionResult &r) {
			if (epoch != epoch_)
				return;
			RdInfo &i = (*info_of(source))[id];
			i.loading = false;
			if (r.reply.ok) {
				i.inventory = source == Source::AdMagnets ? lib::inventory_from_ad_files(r.reply.json) : lib::inventory_from_rd_info(r.reply.json);
				if (source == Source::RdTorrents && (i.inventory.paired ? i.inventory.files.empty() : i.inventory.links.empty()))
					i.error = "Real-Debrid has no links for this torrent yet.";
				else i.have = true;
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
	if (e.source == Source::RdTorrents || (e.source == Source::AdMagnets && !e.has_files)) {
		const std::map<std::string, RdInfo> &infos = e.source == Source::AdMagnets ? ad_info_ : rd_info_;
		auto it = infos.find(e.id);
		lib::Inventory inv;
		if (it == infos.end())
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
	auto run = std::make_shared<Run>(plan.jobs, folder.empty() ? folder_ : folder, plan.title);
	runs_.push_back(run);
	const int n = run->queue.total();
	toasts_.push(n == 1 ? "Adding " + plan.title + " to the queue..." : "Adding " + std::to_string(n) + " downloads to the queue...", ToastKind::Info);
	pump_run(run);
}

void LibraryHub::begin_install(const lib::Plan &plan) {
	if (!plan.ok || plan.installs.empty()) {
		start(plan);   // says why
		return;
	}
	install_ = std::make_shared<lib::InstallRun>(plan.installs);
	pump_install(install_);
}

void LibraryHub::confirm_install() {
	if (!install_ || !install_->ready())
		return;
	install_->go();
	installs_++;
	pump_install(install_);
}

void LibraryHub::retry_install() {
	if (!install_ || !install_->stopped())
		return;
	install_->retry();
	if (install_->adding())
		installs_++;
	pump_install(install_);
}

void LibraryHub::leave_install() { install_.reset(); }

void LibraryHub::pump_install(const std::shared_ptr<lib::InstallRun> &run) {
	const bool adding = run->adding();
	if (std::optional<Request> request = run->next()) {
		router_.submit(std::move(*request), [this, run, adding](const ActionResult &r) {
			if (run != install_ && !adding)
				return;   // the player left before saying yes
			run->accept(r.reply);
			if (adding && run->done())
				installs_--;
			pump_install(run);
		});
		return;
	}
	if (!run->done())
		return;   // an answer is on its way, or the player is asked
	router_.source().refresh();
	if (run == install_) {
		if (run->stopped())
			return;   // the dialog shows why, and offers another try
		install_.reset();
	}
	const bool good = run->succeeded();
	toasts_.push(run->result(), good ? ToastKind::Success : run->partial() ? ToastKind::Warning : ToastKind::Error, good ? 6.0f : 8.0f);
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
		toasts_.push(q.queued() > 0 ? q.message() : "Not enough space where it was going. Choose another drive.", ToastKind::Warning, 6.0f);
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
