#include "text_doc.hpp"

#include "preferences.hpp"

namespace dm {

std::vector<std::string> split_lines(const std::string &text) {
	std::vector<std::string> lines;
	std::string line;
	for (char c : text) {
		if (c == '\n') {
			lines.push_back(line);
			line.clear();
		} else if (c == '\r') {
			continue;
		} else if (c == '\t') {
			line += "  ";
		} else if (static_cast<unsigned char>(c) < 0x20) {
			continue;
		} else {
			line += c;
		}
	}
	if (!line.empty())
		lines.push_back(line);
	return lines;
}

ReleaseNotes parse_release_notes(const std::string &text) {
	ReleaseNotes n;
	std::vector<std::string> all = split_lines(text);
	if (all.empty())
		return n;
	n.title = all[0];
	size_t i = 1;
	while (i < all.size() && all[i].find_first_not_of(' ') == std::string::npos)
		i++;
	size_t end = all.size();
	while (end > i && all[end - 1].find_first_not_of(' ') == std::string::npos)
		end--;
	n.lines.assign(all.begin() + static_cast<std::ptrdiff_t>(i), all.begin() + static_cast<std::ptrdiff_t>(end));
	return n;
}

const std::vector<Notice> &notice_files() {
	static const std::vector<Notice> files{
	    {"Legal notice and parts", "licenses/README.txt"},
	    {"Assets", "assets/NOTICES.txt"},
	    {"QR code library (Nayuki qrcodegen, MIT)", "licenses/title/qrcodegen-LICENSE.txt"},
	};
	return files;
}

std::vector<std::string> notice_lines(const std::string &root, bool *missing) {
	std::vector<std::string> out;
	bool any = false;
	for (const Notice &n : notice_files()) {
		std::string text;
		if (!read_whole_file(root + "/" + n.file, text, 1 << 20))
			continue;
		any = true;
		if (!out.empty())
			out.push_back(std::string());
		out.push_back("== " + n.name + " ==");
		out.push_back(std::string());
		for (std::string &line : split_lines(text))
			out.push_back(std::move(line));
	}
	if (missing)
		*missing = !any;
	return out;
}

} // namespace dm
