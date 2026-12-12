#include "download_settings.hpp"

#include <algorithm>

namespace dm {

DownloadSettings parse_download_settings(const json::Value &doc) {
	DownloadSettings s;
	if (!doc.is_object())
		return s;
	s.known = true;
	s.folder = doc.str("folder");
	s.unpack = doc.flag("unpack");
	s.delete_archives = doc.flag("delete_archives");
	s.auto_remove = doc.flag("auto_remove_completed");
	s.parallel = static_cast<int>(doc.integer("parallel", 2));
	s.connections = static_cast<int>(doc.integer("connections", 0));
	s.date_order = doc.integer("date_order") == 1 ? 1 : 0;
	s.free = doc.has("free") ? doc.integer("free", -1) : -1;
	s.auto_install = doc.flag("auto_install");
	s.delete_after_install = doc.flag("delete_after_install");
	s.install_destination = doc.str("install_destination");
	return s;
}

const std::vector<int> &connection_options() {
	static const std::vector<int> o{0, 1, 2, 4, 6, 8, 12, 16, 24, 32};
	return o;
}
const std::vector<int> &parallel_options() {
	static const std::vector<int> o{1, 2, 3};
	return o;
}

std::string connections_label(int connections) { return connections <= 0 ? std::string("Auto") : std::to_string(connections); }

int option_index(const std::vector<int> &options, int value) {
	int best = 0;
	for (size_t i = 0; i < options.size(); i++)
		if (options[i] <= value)
			best = static_cast<int>(i);
	return best;
}

int stepped_option(const std::vector<int> &options, int value, int delta, bool wrap) {
	const int n = static_cast<int>(options.size());
	if (n == 0)
		return value;
	int i = option_index(options, value) + delta;
	if (wrap)
		i = ((i % n) + n) % n;
	else
		i = std::clamp(i, 0, n - 1);
	return options[static_cast<size_t>(i)];
}

const char *date_order_label(int order) { return order == 1 ? "MM/DD/YY" : "DD/MM/YY"; }

std::string SettingsStore::take_error() {
	std::string e;
	e.swap(error_);
	return e;
}
std::string SettingsStore::take_saved_folder() {
	std::string f;
	f.swap(saved_folder_);
	return f;
}
bool SettingsStore::take_saved() {
	const bool s = saved_;
	saved_ = false;
	return s;
}

void SettingsStore::load() {
	if (loading_)
		return;
	loading_ = true;
	const uint64_t epoch = epoch_;
	router_.submit(api::settings(), [this, epoch](const ActionResult &r) {
		loading_ = false;
		// A change made while the load was in flight is newer than what it read
		if (epoch != epoch_ || saving_ > 0)
			return;
		if (r.reply.ok) {
			value_ = parse_download_settings(r.reply.json);
		} else if (!value_.known) {
			error_ = r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error;
		}
	});
}

void SettingsStore::apply_locally(const SettingsChange &c) {
	if (!c.folder.empty())
		value_.folder = c.folder;
	if (c.unpack >= 0)
		value_.unpack = c.unpack != 0;
	if (c.delete_archives >= 0)
		value_.delete_archives = c.delete_archives != 0;
	if (c.parallel >= 0)
		value_.parallel = c.parallel;
	if (c.connections >= 0)
		value_.connections = c.connections;
	if (c.auto_remove_completed >= 0)
		value_.auto_remove = c.auto_remove_completed != 0;
	if (c.date_order >= 0)
		value_.date_order = c.date_order;
	if (c.auto_install >= 0)
		value_.auto_install = c.auto_install != 0;
	if (c.delete_after_install >= 0)
		value_.delete_after_install = c.delete_after_install != 0;
}

void SettingsStore::change(const SettingsChange &c) {
	++epoch_;
	const DownloadSettings before = value_;
	apply_locally(c);
	saving_++;
	const uint64_t epoch = epoch_;
	const std::string folder = c.folder;
	router_.submit(api::settings_change(c), [this, before, epoch, folder](const ActionResult &r) {
		saving_--;
		if (r.reply.ok) {
			// Only the newest answer is the truth: an older one would undo a change made after it
			if (epoch == epoch_)
				value_ = parse_download_settings(r.reply.json);
			saved_ = true;
			if (!folder.empty())
				saved_folder_ = folder;
		} else {
			error_ = r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error;
			if (epoch == epoch_)
				value_ = before;
			load();
		}
	});
}

void SettingsStore::set_unpack(bool on) {
	SettingsChange c;
	c.unpack = on ? 1 : 0;
	change(c);
}
void SettingsStore::set_delete_archives(bool on) {
	SettingsChange c;
	c.delete_archives = on ? 1 : 0;
	change(c);
}
void SettingsStore::set_auto_remove(bool on) {
	SettingsChange c;
	c.auto_remove_completed = on ? 1 : 0;
	change(c);
}
void SettingsStore::set_parallel(int n) {
	SettingsChange c;
	c.parallel = n;
	change(c);
}
void SettingsStore::set_connections(int n) {
	SettingsChange c;
	c.connections = n;
	change(c);
}
void SettingsStore::set_date_order(int order) {
	SettingsChange c;
	c.date_order = order == 1 ? 1 : 0;
	change(c);
}
void SettingsStore::set_auto_install(bool on) {
	SettingsChange c;
	c.auto_install = on ? 1 : 0;
	change(c);
}
void SettingsStore::set_delete_after_install(bool on) {
	SettingsChange c;
	c.delete_after_install = on ? 1 : 0;
	change(c);
}
void SettingsStore::set_folder(const std::string &folder) {
	SettingsChange c;
	c.folder = folder;
	change(c);
}

} // namespace dm
