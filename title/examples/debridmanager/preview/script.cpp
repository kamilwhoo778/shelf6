/*
 * Debrid Manager - the Mac preview's scripted pad (DM_PREVIEW_INPUT).
 *
 * "down,down,cross" presses D-pad down at frame 30, again at 36 and CROSS at 42: one press every 6 frames
 * from frame 30, so the scene's entrance has settled and every press is seen on a frame of its own.
 *
 * Copyright (C) 2026 JohninNL
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "preview.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace dm::preview {

namespace {

constexpr uint32_t firstFrame = 150; // after the startup screen has handed over to the shell
constexpr uint32_t framesPerPress = 6;

struct Press {
	const char *word;
	hui::Action action;
	hui::Direction direction;
};

const Press presses[] = {
	{ "up", hui::Action::up, hui::Direction::up },
	{ "down", hui::Action::down, hui::Direction::down },
	{ "left", hui::Action::left, hui::Direction::left },
	{ "right", hui::Action::right, hui::Direction::right },
	{ "cross", hui::Action::confirm, hui::Direction::none },
	{ "circle", hui::Action::back, hui::Direction::none },
	{ "triangle", hui::Action::north, hui::Direction::none },
	{ "square", hui::Action::west, hui::Direction::none },
	{ "l1", hui::Action::page_prev, hui::Direction::none },
	{ "r1", hui::Action::page_next, hui::Direction::none },
	{ "l2", hui::Action::jump_prev, hui::Direction::none },
	{ "r2", hui::Action::jump_next, hui::Direction::none },
	{ "options", hui::Action::menu, hui::Direction::none },
};

std::vector<const Press *> script()
{
	std::vector<const Press *> list;
	const char *text = std::getenv("DM_PREVIEW_INPUT");
	if (!text) {
		return list;
	}
	std::istringstream words(text);
	for (std::string word; std::getline(words, word, ',');) {
		while (!word.empty() && word.front() == ' ') {
			word.erase(word.begin());
		}
		while (!word.empty() && word.back() == ' ') {
			word.pop_back();
		}
		if (word.empty()) {
			continue;
		}
		const Press *found = nullptr;
		for (const Press &press : presses) {
			if (word == press.word) {
				found = &press;
			}
		}
		if (!found) {
			std::fprintf(stderr, "DM_PREVIEW_INPUT: no button \"%s\" (up down left right cross circle triangle square l1 r1 l2 r2 options)\n",
				word.c_str());
			std::exit(2);
		}
		list.push_back(found);
	}
	return list;
}

} // namespace

hui::InputFrame input_at(uint32_t frame)
{
	static const std::vector<const Press *> list = script();
	hui::InputFrame input;
	input.connected = true;
	if (frame < firstFrame || (frame - firstFrame) % framesPerPress != 0) {
		return input;
	}
	const size_t index = (frame - firstFrame) / framesPerPress;
	if (index >= list.size()) {
		return input;
	}
	const Press &press = *list[index];
	input.pressed = hui::action_bit(press.action);
	input.held = input.pressed;
	input.nav = press.direction;
	return input;
}

} // namespace dm::preview
