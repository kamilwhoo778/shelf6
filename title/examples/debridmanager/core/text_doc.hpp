// The text views of the About page: what's new (the embedded release-notes.txt) and the notices the template stages
// (LEGAL.txt, licenses/README.txt, assets/NOTICES.txt, qrcodegen's licence). Plain text in, lines out; the kit wraps
// the lines to the panel and scrolls them.
#pragma once

#include <string>
#include <vector>

namespace dm {

struct ReleaseNotes {
	std::string title;                 // the first line, "Debrid Manager 2.0.0"
	std::vector<std::string> lines;    // the rest, without leading blank lines; bullets stay as written ("- ...")
	bool empty() const { return lines.empty(); }
};
// AGENTS.md: the release title on the first line, then a blank line and the bullets
ReleaseNotes parse_release_notes(const std::string &text);

// Splits on \n (and \r\n); tabs become two spaces; a stray control character is dropped
std::vector<std::string> split_lines(const std::string &text);

struct Notice {
	std::string name;     // "Legal notice and parts"
	std::string file;     // relative to the title's folder
};
// The staged notices, in reading order. A file that is missing is skipped by notice_text.
const std::vector<Notice> &notice_files();
// The notices as one document: each one under its heading, a blank line between. `root` is the title's folder
// (/app0 on the console); `missing` is set when none could be read.
std::vector<std::string> notice_lines(const std::string &root, bool *missing = nullptr);

} // namespace dm
