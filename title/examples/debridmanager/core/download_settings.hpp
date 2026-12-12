// The download settings the service keeps (GET/POST settings: src/api.c send_settings, route_settings), as the web
// page's Settings > Downloads and Console pages used them, without the GPU.
#pragma once

#include "results.hpp"

#include <string>
#include <vector>

namespace dm {

struct DownloadSettings {
	bool known = false;          // an answer has arrived
	std::string folder;          // where downloads go
	bool unpack = false;
	bool delete_archives = false;
	bool auto_remove = false;    // remove finished entries 30 seconds after they finish
	int parallel = 2;            // files at a time
	int connections = 0;         // per file, 0 = automatic
	int date_order = 0;          // 0: DD/MM/YY, 1: MM/DD/YY
	int64_t free = -1;           // free bytes in the folder, -1 unknown
	// debrid-manager: Task 10b. Installing finished downloads (the service's auto_install, delete_after_install, install_destination)
	bool auto_install = false;           // install what finishes by itself, with the title closed too
	bool delete_after_install = false;   // remove the files once the installation is confirmed
	std::string install_destination;
};
DownloadSettings parse_download_settings(const json::Value &doc);

// What a stepper offers, in order. The service stores any number; one that is not here (set from the phone page long
// ago) counts as the nearest smaller option.
const std::vector<int> &connection_options();   // 0 (Auto), 1, 2, 4, 6, 8, 12, 16, 24, 32 (web: #connections)
const std::vector<int> &parallel_options();     // 1, 2, 3 (web: #parallel)
std::string connections_label(int connections); // "Auto", "4"
int option_index(const std::vector<int> &options, int value);
// The option `delta` steps from the current one; stays at the ends unless wrap
int stepped_option(const std::vector<int> &options, int value, int delta, bool wrap);
const char *date_order_label(int order);        // "DD/MM/YY" or "MM/DD/YY"

// Loads the settings, and writes each change exactly as web/app.js does (saveSettings): the changed field only, then the
// answer (the whole settings) replaces what is held. A change shows at once; if the service refuses, the old value comes
// back and error() says why.
class SettingsStore {
public:
	explicit SettingsStore(ResultRouter &router) : router_(router) {}

	const DownloadSettings &value() const { return value_; }
	bool loading() const { return loading_; }
	bool saving() const { return saving_ > 0; }
	// The last failure in plain words; take_error() hands it out once
	const std::string &error() const { return error_; }
	std::string take_error();
	// Folder changes that were saved: take_saved() is the path, once (the page says "Downloads now go to ...")
	std::string take_saved_folder();
	bool take_saved();

	void load();          // GET settings
	void change(const SettingsChange &change);
	// Convenience
	void set_unpack(bool on);
	void set_delete_archives(bool on);
	void set_auto_remove(bool on);
	void set_parallel(int n);
	void set_connections(int n);
	void set_date_order(int order);
	void set_auto_install(bool on);
	void set_delete_after_install(bool on);
	void set_folder(const std::string &folder);

private:
	void apply_locally(const SettingsChange &c);
	ResultRouter &router_;
	DownloadSettings value_;
	bool loading_ = false;
	int saving_ = 0;
	uint64_t epoch_ = 0;
	std::string error_;
	std::string saved_folder_;
	bool saved_ = false;
};

} // namespace dm
