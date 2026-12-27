#include "rail.hpp"

#include <algorithm>

namespace dm {

RailModel::RailModel(std::optional<std::vector<SectionId>> remembered, SectionId last_open, bool browse)
    : last_open_(last_open), browse_(browse), known_(remembered.has_value()) {
	set_services(remembered.value_or(std::vector<SectionId>{}));
}

void RailModel::show_browse(bool visible) {
	browse_ = visible;
	set_services(service_list());
}

void RailModel::set_services(const std::vector<SectionId> &services) {
	items_ = services;
	services_ = static_cast<int>(services.size());
	if (services_ > 0)
		items_.push_back(SectionId::Search);   // without an account there is nowhere to add what it finds
	if (browse_)
		items_.push_back(SectionId::Browse);
	items_.insert(items_.end(), {SectionId::Downloads, SectionId::Install, SectionId::Settings});
}

int RailModel::index_of(SectionId id) const {
	const auto it = std::find(items_.begin(), items_.end(), id);
	return it == items_.end() ? -1 : static_cast<int>(it - items_.begin());
}

SectionId RailModel::step(SectionId current, int delta) const {
	const int at = index_of(current);
	if (at < 0)
		return items_.front();
	return items_[static_cast<size_t>(std::clamp(at + delta, 0, static_cast<int>(items_.size()) - 1))];
}

SectionId RailModel::preferred() const { return has(last_open_) ? last_open_ : items_.front(); }

SectionId RailModel::first() const {
	if (!known_)
		return SectionId::Downloads;
	return services_ > 0 ? preferred() : SectionId::Settings;   // no account: Settings > Accounts, where one is connected
}

void RailModel::account_added(SectionId id) {
	if (!is_provider(id) || has(id))
		return;
	if (services_ == 0)
		opens_ = id;
	added_.push_back({id});
	std::vector<SectionId> services = service_list();
	services.insert(std::upper_bound(services.begin(), services.end(), id), id);   // the list's order is the enum's
	set_services(services);
}

RailModel::Move RailModel::update(const Snapshot &snapshot, SectionId current) {
	if (current != SectionId::Settings)
		opens_.reset();   // the player went elsewhere after the first sign-in
	// An answer without the list of services (the service is starting, or an error) says nothing: what is shown stays
	if (!snapshot.status.has() || !snapshot.status.value["providers"].is_object())
		return {};
	const bool first_answer = !answered_;
	if (snapshot.status.at_ms != answer_at_)
		for (Added &a : added_)
			a.answers++;
	answer_at_ = snapshot.status.at_ms;
	answered_ = known_ = true;
	// The first answer after a sign-in may have been on its way already; the second one is believed
	added_.erase(std::remove_if(added_.begin(), added_.end(),
	                            [&](const Added &a) { return provider_signed_in(snapshot, a.id) || a.answers >= 2; }),
	             added_.end());

	std::vector<SectionId> services;
	for (int i = 0; i < kSectionCount; i++) {
		const SectionId id = static_cast<SectionId>(i);
		if (provider_signed_in(snapshot, id) || std::any_of(added_.begin(), added_.end(), [id](const Added &a) { return a.id == id; }))
			services.push_back(id);
	}
	set_services(services);

	if (opens_ && provider_signed_in(snapshot, *opens_)) {
		const SectionId id = *opens_;
		opens_.reset();
		return {Move::Kind::Section, id};
	}
	const bool shown = has(current);
	if (first_answer && !(touched_ && shown)) {
		if (services_ == 0)
			return {Move::Kind::Accounts, SectionId::Settings};
		if (!shown || !is_provider(current))
			return {Move::Kind::Section, preferred()};
	}
	if (!shown)
		return {Move::Kind::Section, items_.front()};
	return {};
}

} // namespace dm
