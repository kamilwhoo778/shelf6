#include "folder_browser.hpp"

#include <algorithm>
#include <cctype>

namespace dm {

DirListing parse_dirs(const json::Value &doc) {
	DirListing d;
	if (!doc.is_object() || !doc.has("path"))
		return d;
	d.ok = true;
	d.path = doc.str("path");
	d.parent = doc["parent"].is_string() ? doc["parent"].as_string() : std::string();
	d.free = doc.has("free") ? doc.integer("free", -1) : -1;
	for (const json::Value &r : doc["roots"].items())
		if (r.is_string())
			d.roots.push_back(r.as_string());
	for (const json::Value &n : doc["dirs"].items())
		if (n.is_string())
			d.dirs.push_back(n.as_string());
	for (const json::Value &f : doc["files"].items())
		d.files.push_back({f.str("name"), f.integer("size")});
	return d;
}

std::string root_label(const std::string &root) {
	if (root.compare(0, 8, "/mnt/usb") == 0 && root.size() > 8)
		return "USB " + root.substr(8);
	if (root.compare(0, 8, "/mnt/ext") == 0 && root.size() > 8)
		return "Extended drive " + root.substr(8);
	if (root == "/data")
		return "Internal storage";
	return root;
}

std::string join_path(const std::string &base, const std::string &name) {
	std::string b = base;
	while (b.size() > 1 && b.back() == '/')
		b.pop_back();
	if (b == "/")
		b.clear();
	return b + "/" + name;
}

std::string clean_folder_name(const std::string &name) {
	std::string s;
	for (char c : name)
		s += (c == '/' || c == '\\') ? '_' : c;
	size_t a = 0, b = s.size();
	while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
		a++;
	while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
		b--;
	s = s.substr(a, b - a);
	if (s.empty() || s == "." || s == "..")
		return std::string();
	return s;
}

std::string parent_of(const std::string &path) {
	std::string p = path;
	while (p.size() > 1 && p.back() == '/')
		p.pop_back();
	const size_t slash = p.rfind('/');
	if (slash == std::string::npos || slash == 0)
		return std::string();
	return p.substr(0, slash);
}

std::vector<Crumb> breadcrumbs(const std::string &path, const std::vector<std::string> &roots) {
	std::vector<Crumb> out;
	if (path.empty())
		return out;
	// the drive that holds the path: the longest root that is it or above it
	std::string root;
	for (const std::string &r : roots) {
		const bool inside = path == r || (path.size() > r.size() && path.compare(0, r.size(), r) == 0 && path[r.size()] == '/');
		if (inside && r.size() > root.size())
			root = r;
	}
	if (root.empty()) {
		// not under a known drive: the first folder is the start
		const size_t slash = path.find('/', 1);
		root = slash == std::string::npos ? path : path.substr(0, slash);
	}
	out.push_back({root_label(root), root});
	std::string at = root;
	size_t pos = root.size();
	while (pos < path.size()) {
		while (pos < path.size() && path[pos] == '/')
			pos++;
		const size_t end = path.find('/', pos);
		const std::string part = path.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
		if (part.empty())
			break;
		at = join_path(at, part);
		out.push_back({part, at});
		if (end == std::string::npos)
			break;
		pos = end;
	}
	return out;
}

void FolderBrowser::close() {
	opened_ = false;
	++epoch_;
	loading_ = 0;
	message_.clear();
}

void FolderBrowser::open(const std::string &start) {
	opened_ = true;
	message_.clear();
	listing_ = DirListing();
	++version_;
	const uint64_t epoch = ++epoch_;
	std::string p = start;
	while (p.size() > 1 && p.back() == '/')
		p.pop_back();
	if (p.empty())
		p = "/data";
	walk(p, 12, epoch);
}

void FolderBrowser::walk(std::string path, int steps, uint64_t epoch) {
	// the web page's openPicker: walk up from the typed folder to the first one that exists, then /data
	if (steps <= 0 || path.empty()) {
		browse("/data", false, nullptr, epoch);
		return;
	}
	browse(path, true, [this, path, steps, epoch](bool ok) {
		if (ok)
			return;
		walk(parent_of(path), steps - 1, epoch);
	}, epoch);
}

void FolderBrowser::browse(const std::string &path, bool quiet, std::function<void(bool)> done, uint64_t epoch) {
	loading_++;
	router_.submit(api::dirs(path), [this, path, quiet, done, epoch](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		loading_--;
		DirListing d = r.reply.ok ? parse_dirs(r.reply.json) : DirListing();
		if (d.ok) {
			if (!d.roots.empty())
				roots_ = d.roots;
			listing_ = std::move(d);
			message_.clear();
			++version_;
			if (done)
				done(true);
			return;
		}
		if (!quiet)
			message_ = r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error;
		if (done)
			done(false);
	});
}

void FolderBrowser::go(const std::string &path) {
	if (!opened_)
		return;
	message_.clear();
	browse(path, false, nullptr, epoch_);
}

void FolderBrowser::enter(const std::string &name) { go(join_path(listing_.path, name)); }

void FolderBrowser::up() {
	if (can_go_up())
		go(listing_.parent);
}

void FolderBrowser::refresh() {
	if (!listing_.path.empty())
		go(listing_.path);
}

void FolderBrowser::make_folder(const std::string &name) {
	const std::string clean = clean_folder_name(name);
	if (clean.empty()) {
		message_ = "Type a name for the new folder.";
		return;
	}
	if (listing_.path.empty())
		return;
	const std::string path = join_path(listing_.path, clean);
	const uint64_t epoch = epoch_;
	message_.clear();
	loading_++;
	router_.submit(api::mkdir(path), [this, path, epoch](const ActionResult &r) {
		if (epoch != epoch_)
			return;
		loading_--;
		if (!r.reply.ok) {
			message_ = r.reply.unreachable ? "The Debrid Manager service did not answer." : r.reply.error;
			return;
		}
		browse(path, false, nullptr, epoch);
	});
}

} // namespace dm
