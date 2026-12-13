// When something does not fit its drive: what the service says about the room (GET space) and the offer made to the user,
// without the GPU. The offer lists the other drives that hold it, the roomiest first (the service counted them with the same
// accounting as the drive in question), and says plainly when none does. The screens (kit/space_dialog.cpp) draw it; the library hub
// and the Downloads screen decide what choosing a drive does.
//
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace dm {

// One of the other drives in the service's answer: where it would go there and what it has for it
struct SpaceDrive {
	std::string root;             // "/mnt/usb0"
	std::string folder;           // "/mnt/usb0/debrid-downloads": the same folder on that drive
	int64_t free = -1;            // after what is queued there and the console's own reserve
	int64_t free_now = -1;        // what the drive says it has
	int64_t need = 0;             // what the downloads take on that drive (its own cluster size counts)
	bool fits = false;
	bool fat32 = false;
};

// What GET space answers
struct SpaceAnswer {
	bool known = false;           // there was an answer to read
	int64_t free = -1;            // after everything queued or being unpacked there has arrived: -1 when not known
	int64_t free_now = -1;        // what the drive says it has
	int64_t pending = 0;          // what the queued downloads and unpacks there still have to write
	int64_t need = 0;             // what was asked about
	bool fits = true;
	bool fat32 = false;           // the drive is FAT32
	std::string why;              // "" (it fits), "space" or "fat32" (a single file of 4 GiB or more cannot go there)
	std::string root;             // the drive that holds the folder asked about: "/data", "/mnt/usb0"
	std::vector<SpaceDrive> drives;   // the other drives (when the request asked for them)
};
SpaceAnswer parse_space(const json::Value &doc);

// "Internal storage", "USB 0", "Extended drive 0" for a drive's root (or any path on it)
std::string drive_name(const std::string &root_or_path);

// A drive that holds it, as a row of the dialog
struct SpaceChoice {
	std::string label;            // "USB 0"
	std::string detail;           // "312 GB free"
	std::string folder;           // where it would go: "/mnt/usb0/debrid-downloads"
	int64_t free = 0;
};

struct SpaceOffer {
	std::string heading;          // "Not enough space", "Too big for this drive"
	std::string body;             // what is needed and what is there, plainly
	std::string drives_title;     // the line above the rows: "Put it on", empty when there are no rows
	std::vector<SpaceChoice> choices;   // the drives that hold it, roomiest first: the first is preselected
	std::string none;             // when no drive holds it: how far the roomiest is from it ("USB 0 would still need 2.1 GB more")
};

// The offer for `answer`, which was asked about `folder`. `error` is the service's own refusal (a download that did not fit
// although the check said it would, because the room changed in between): used when the answer itself does not say.
SpaceOffer make_offer(const SpaceAnswer &answer, const std::string &folder, const std::string &error = std::string());

// ---------- the free space the screens show ----------

// What the status strip says: "179 GB free", "179 GB free after downloads" while something there is still to arrive, and
// the drive's name first when the download folder is not on the internal storage ("USB 0: 179 GB free after downloads").
// `compact` is the same with "after queue" for a strip that has no room for the longer one. Both empty when the free space is not known.
struct StripSpace {
	std::string text, compact;
};
StripSpace strip_space(const json::Value &space);

// The Downloads screen's line: "Internal storage: 412 GB free now, 179 GB after the queue" while something is still to arrive,
// "Internal storage: 412 GB free" when not. Empty when not known.
std::string downloads_space_line(const json::Value &space);

} // namespace dm
