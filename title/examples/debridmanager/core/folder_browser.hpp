// Browsing the console's folders for the folder picker (web: pickFolder, openPicker, browse), over GET dirs and POST mkdir,
// without the GPU. The drives are the service's `roots`: /data (internal storage) and each USB or extended drive.
#pragma once

#include "results.hpp"

#include <string>
#include <vector>

namespace dm {

struct DirFile {
	std::string name;
	int64_t size = 0;
};

// What GET dirs?path= answers
struct DirListing {
	bool ok = false;
	std::string path;
	std::string parent;                 // empty when this is a top folder
	int64_t free = -1;                  // free bytes, -1 unknown
	std::vector<std::string> roots;     // "/data", "/mnt/usb0", ...
	std::vector<std::string> dirs;      // sub folder names, sorted by the service
	std::vector<DirFile> files;
};
DirListing parse_dirs(const json::Value &doc);

// "Internal storage", "USB 0" (web: the roots as buttons: "USB " + the number, "Ext " + the number)
std::string root_label(const std::string &root);

// One step of the path shown above the list: the drive, then each folder below it
struct Crumb {
	std::string label;
	std::string path;
};
std::vector<Crumb> breadcrumbs(const std::string &path, const std::vector<std::string> &roots);

// "/data/a" + "b" = "/data/a/b"; no doubled slash
std::string join_path(const std::string &base, const std::string &name);
// A folder name as the web page sends it: "/" and "\" become "_" (web: name.replace(/[\/\\]/g, "_")). Empty when the
// name is nothing to make (blank, ".", "..").
std::string clean_folder_name(const std::string &name);
// The folder to start from when the one asked for is gone: walks up to the first that exists is the browser's job
std::string parent_of(const std::string &path);

class FolderBrowser {
public:
	explicit FolderBrowser(ResultRouter &router) : router_(router) {}

	// Opens at `start` (a folder that may be gone): that folder, else the nearest one above it that exists (at most 12 steps
	// up, as the web page does), else /data.
	void open(const std::string &start);
	void close();
	bool opened() const { return opened_; }

	void go(const std::string &path);       // a drive or a breadcrumb
	void enter(const std::string &name);    // a sub folder of the current one
	void up();
	void refresh();
	// POST mkdir for name inside the current folder, then enter it. The answer is a message in message() on failure.
	void make_folder(const std::string &name);

	bool loading() const { return loading_ > 0; }
	const DirListing &listing() const { return listing_; }
	const std::string &path() const { return listing_.path; }
	bool can_go_up() const { return !listing_.parent.empty(); }
	// The last failure (a folder that cannot be opened or made), plain language; empty when none
	const std::string &message() const { return message_; }
	// Roots remembered from the first answer, so the drive chips stay while a folder is loading
	const std::vector<std::string> &roots() const { return roots_; }
	uint32_t version() const { return version_; }   // grows with each new listing: a view rebuilds its rows from it

private:
	void walk(std::string path, int steps, uint64_t epoch);
	void browse(const std::string &path, bool quiet, std::function<void(bool)> done, uint64_t epoch);

	ResultRouter &router_;
	bool opened_ = false;
	int loading_ = 0;
	uint64_t epoch_ = 0;
	uint32_t version_ = 0;
	DirListing listing_;
	std::vector<std::string> roots_;
	std::string message_;
};

} // namespace dm
