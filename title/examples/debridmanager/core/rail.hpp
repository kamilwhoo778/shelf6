// The list on the left (the rail): which services it shows, where the app starts, and when it has to go somewhere by itself.
// Only the services this console is signed in to are listed; Settings > Accounts lists all of them. No drawing here:
// kit/app.cpp draws what this says, and moves where it says.
#pragma once

#include "shell_model.hpp"

#include <optional>
#include <vector>

namespace dm {

class RailModel {
public:
	struct Move {
		enum class Kind {
			None,
			Section,    // open `section`
			Accounts,   // open Settings > Accounts, to connect a service
		} kind = Kind::None;
		SectionId section = SectionId::Downloads;
	};

	// `remembered`: the services of the last run, nullopt when they are not known (a first run, a version before 2.2.0).
	// `last_open`: the service the library was last open on.
	RailModel(std::optional<std::vector<SectionId>> remembered, SectionId last_open, bool browse = false);
	void show_browse(bool visible);

	// Where the app starts, before the service has answered
	SectionId first() const;
	// Once a frame, with the section on screen: where the app has to go, if anywhere
	Move update(const Snapshot &snapshot, SectionId current);
	// The player moved or pressed something: the first answer no longer chooses a section for them
	void touched() { touched_ = true; }
	// A sign-in finished: its item is there at once, without waiting for the next status
	void account_added(SectionId id);

	bool ready() const { return known_; }                             // the services are known: remembered, or the status has answered
	const std::vector<SectionId> &items() const { return items_; }    // top to bottom
	int services() const { return services_; }                        // how many of them, at the top, are services
	std::vector<SectionId> service_list() const { return {items_.begin(), items_.begin() + services_}; }
	int index_of(SectionId id) const;                                 // its place, -1 when it is not shown
	SectionId step(SectionId current, int delta) const;               // up and down: stops at the ends

private:
	bool has(SectionId id) const { return index_of(id) >= 0; }
	void set_services(const std::vector<SectionId> &services);
	SectionId preferred() const;   // the service last open, else the first item

	// A sign-in that finished here, until the status names it
	struct Added {
		SectionId id;
		int answers = 0;   // status answers since then that did not
	};

	SectionId last_open_;
	std::vector<SectionId> items_;
	int services_ = 0;
	bool browse_ = false;
	bool known_ = false;
	bool answered_ = false;   // the status has answered in this run
	bool touched_ = false;
	int64_t answer_at_ = 0;   // Snapshot::status.at_ms of the last answer seen
	std::vector<Added> added_;
	std::optional<SectionId> opens_;   // the first account: its library opens when the status names it
};

} // namespace dm
