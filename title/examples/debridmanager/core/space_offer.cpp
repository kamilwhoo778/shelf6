#include "space_offer.hpp"

#include "accounts.hpp"
#include "shell_model.hpp"

#include <algorithm>

namespace dm {

SpaceAnswer parse_space(const json::Value &doc) {
	SpaceAnswer a;
	if (!doc.is_object() || !doc.has("fits"))
		return a;
	a.known = true;
	a.free = doc.has("free") ? doc.integer("free", -1) : -1;
	a.free_now = doc.has("free_now") ? doc.integer("free_now", -1) : -1;
	a.pending = doc.integer("pending");
	a.need = doc.integer("need");
	a.fits = doc.flag("fits", true);
	a.fat32 = doc.flag("fat32");
	a.why = doc.str("why");
	a.root = doc.str("root");
	for (const json::Value &d : doc["drives"].items()) {
		SpaceDrive v;
		v.root = d.str("root");
		v.folder = d.str("folder");
		v.free = d.has("free") ? d.integer("free", -1) : -1;
		v.free_now = d.has("free_now") ? d.integer("free_now", -1) : -1;
		v.need = d.integer("need");
		v.fits = d.flag("fits");
		v.fat32 = d.flag("fat32");
		if (!v.root.empty() && !v.folder.empty())
			a.drives.push_back(std::move(v));
	}
	return a;
}

std::string drive_name(const std::string &root_or_path) { return drive_label(root_or_path); }

SpaceOffer make_offer(const SpaceAnswer &a, const std::string &folder, const std::string &error) {
	SpaceOffer o;
	const std::string here = drive_name(a.root.empty() ? folder : a.root);
	if (a.known && a.why == "fat32") {
		o.heading = "Too big for this drive";
		o.body = here + " is FAT32, which cannot hold a file of 4 GB or more.";
	} else if (a.known && !a.fits) {
		o.heading = "Not enough space";
		o.body = "It needs " + format_bytes(a.need) + (a.free >= 0 ? ", and " + here + " has " + format_bytes(a.free) + " free." : ".");
	} else {
		o.heading = "Not enough space";
		o.body = error.empty() ? "There is not enough room on " + here + "." : error;
	}

	std::vector<const SpaceDrive *> fitting;
	const SpaceDrive *best = nullptr;
	for (const SpaceDrive &d : a.drives) {
		if (d.fits && d.free >= 0)
			fitting.push_back(&d);
		if (d.free >= 0 && !d.fat32 && (!best || d.free > best->free))
			best = &d;
	}
	std::stable_sort(fitting.begin(), fitting.end(), [](const SpaceDrive *x, const SpaceDrive *y) { return x->free > y->free; });
	for (const SpaceDrive *d : fitting)
		o.choices.push_back({drive_name(d->root), format_bytes(d->free) + " free", d->folder, d->free});

	if (!o.choices.empty()) {
		o.drives_title = "Choose a drive for it";
	} else if (a.known) {
		if (a.drives.empty())
			o.none = "There is no other drive to use.";
		else if (a.why == "fat32" && !best)
			o.none = "No other drive can hold a file of 4 GB or more.";
		else if (best && best->need > best->free)
			o.none = drive_name(best->root) + " has the most room and would still need " + format_bytes(best->need - best->free) + " more.";
		else
			o.none = "No other drive has room for it.";
	}
	return o;
}

namespace {

// The drive's name when it is not the internal storage: "USB 0: "
std::string drive_prefix(const std::string &root) {
	if (root.empty())
		return std::string();
	const std::string name = drive_name(root);
	return name == "Internal storage" ? std::string() : name + ": ";
}

} // namespace

StripSpace strip_space(const json::Value &space) {
	StripSpace s;
	const int64_t free = space.has("free") ? space.integer("free", -1) : -1;
	if (free < 0)
		return s;
	const std::string lead = drive_prefix(space.str("root")) + format_bytes(free) + " free";
	const bool arriving = space.integer("pending") > 0;
	s.text = lead + (arriving ? " after downloads" : "");
	s.compact = lead + (arriving ? " after queue" : "");
	return s;
}

std::string downloads_space_line(const json::Value &space) {
	const int64_t free = space.has("free") ? space.integer("free", -1) : -1;
	const int64_t now = space.has("free_now") ? space.integer("free_now", -1) : -1;
	if (free < 0 && now < 0)
		return std::string();
	const std::string root = space.str("root");
	const std::string name = root.empty() ? std::string("Storage") : drive_name(root);
	if (space.integer("pending") > 0 && free >= 0 && now >= 0)
		return name + ": " + format_bytes(now) + " free now, " + format_bytes(free) + " after the queue";
	return name + ": " + format_bytes(free >= 0 ? free : now) + " free";
}

} // namespace dm
