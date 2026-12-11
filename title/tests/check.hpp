// A tiny assertion kit for the host tests: no dependencies.
#pragma once

#include <cstdio>
#include <iostream>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace check {

inline int &failures() { static int n = 0; return n; }
inline int &checks() { static int n = 0; return n; }
inline std::vector<std::pair<std::string, std::function<void()>>> &tests() {
	static std::vector<std::pair<std::string, std::function<void()>>> t;
	return t;
}
struct Registrar {
	Registrar(const char *name, std::function<void()> fn) { tests().emplace_back(name, std::move(fn)); }
};

inline int run_all() {
	for (auto &t : tests()) {
		int before = failures();
		t.second();
		std::printf("%s %s\n", failures() == before ? "ok  " : "FAIL", t.first.c_str());
	}
	std::printf("%zu tests, %d checks, %d failed\n", tests().size(), checks(), failures());
	return failures() ? 1 : 0;
}

} // namespace check

#define TEST(name) \
	static void test_##name(); \
	static check::Registrar registrar_##name(#name, test_##name); \
	static void test_##name()

#define CHECK(cond) \
	do { \
		check::checks()++; \
		if (!(cond)) { \
			check::failures()++; \
			std::printf("  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		} \
	} while (0)

#define CHECK_EQ(a, b) \
	do { \
		check::checks()++; \
		auto va_ = (a); \
		auto vb_ = (b); \
		if (!(va_ == vb_)) { \
			check::failures()++; \
			std::printf("  %s:%d: CHECK_EQ failed: %s == %s\n", __FILE__, __LINE__, #a, #b); \
			std::cout << "    left:  " << va_ << "\n    right: " << vb_ << "\n"; \
		} \
	} while (0)

#define TEST_MAIN() int main() { return check::run_all(); }
