#include "check.hpp"
#include "json.hpp"

using namespace dm::json;

static Value ok(const std::string &text) {
	ParseResult r = parse(text);
	if (!r.ok)
		std::printf("  parse failed for %s: %s\n", text.c_str(), r.error.c_str());
	CHECK(r.ok);
	return r.value;
}

static bool bad(const std::string &text) {
	ParseResult r = parse(text);
	return !r.ok && !r.error.empty() && r.value.is_null();
}

TEST(json_scalars) {
	CHECK(ok("null").is_null());
	CHECK(ok("true").as_bool());
	CHECK(!ok("false").as_bool(true));
	CHECK_EQ(ok("\"hi\"").as_string(), std::string("hi"));
	CHECK_EQ(ok("  42  ").as_int(), (int64_t)42);
}

TEST(json_numbers) {
	Value v = ok("12");
	CHECK(v.is_integer());
	CHECK_EQ(v.as_int(), (int64_t)12);
	CHECK_EQ(v.as_double(), 12.0);
	v = ok("-0");
	CHECK(v.is_integer());
	CHECK_EQ(v.as_int(), (int64_t)0);
	v = ok("1.5");
	CHECK(v.is_number() && !v.is_integer());
	CHECK_EQ(v.as_double(), 1.5);
	CHECK_EQ(v.as_int(), (int64_t)1);
	CHECK_EQ(ok("-1.5").as_int(), (int64_t)-1);
	v = ok("1e3");
	CHECK(!v.is_integer());
	CHECK_EQ(v.as_int(), (int64_t)1000);
	CHECK_EQ(ok("2.5E-1").as_double(), 0.25);
	// int64 limits
	CHECK_EQ(ok("9223372036854775807").as_int(), (int64_t)9223372036854775807ll);
	CHECK(ok("9223372036854775807").is_integer());
	CHECK_EQ(ok("-9223372036854775808").as_int(), (int64_t)(-9223372036854775807ll - 1));
	v = ok("9223372036854775808"); // one too many: a double only
	CHECK(v.is_number() && !v.is_integer());
	CHECK_EQ(v.as_int(77), (int64_t)77);
	CHECK(v.as_double() > 9.2e18);
	CHECK_EQ(ok("1e400").as_int(5), (int64_t)5); // infinity does not fit
	// sizes the service reports are well inside the range
	CHECK_EQ(ok("1099511627776").as_int(), (int64_t)1099511627776ll);
}

TEST(json_bad_numbers) {
	CHECK(bad("01"));
	CHECK(bad("-"));
	CHECK(bad("1."));
	CHECK(bad(".5"));
	CHECK(bad("1e"));
	CHECK(bad("1e+"));
	CHECK(bad("+1"));
	CHECK(bad("0x10"));
	CHECK(bad("NaN"));
	CHECK(bad("Infinity"));
}

TEST(json_strings) {
	CHECK_EQ(ok("\"a\\nb\\t\\\"q\\\\ \\/ \\b\\f\\r\"").as_string(), std::string("a\nb\t\"q\\ / \b\f\r"));
	CHECK_EQ(ok("\"\\u0041\\u00e9\\u20ac\"").as_string(), std::string("A\xC3\xA9\xE2\x82\xAC"));
	// a surrogate pair is one 4-byte character
	CHECK_EQ(ok("\"\\ud83d\\ude00\"").as_string(), std::string("\xF0\x9F\x98\x80"));
	CHECK_EQ(ok("\"\\uD83D\\uDE00x\"").as_string(), std::string("\xF0\x9F\x98\x80x"));
	// raw UTF-8 passes through
	CHECK_EQ(ok("\"caf\xC3\xA9\"").as_string(), std::string("caf\xC3\xA9"));
	// a lone surrogate becomes U+FFFD, and the escape after a lone high one stays itself
	CHECK_EQ(ok("\"\\ud83d\"").as_string(), std::string("\xEF\xBF\xBD"));
	CHECK_EQ(ok("\"\\ude00\"").as_string(), std::string("\xEF\xBF\xBD"));
	CHECK_EQ(ok("\"\\ud83d\\u0041\"").as_string(), std::string("\xEF\xBF\xBD" "A"));
	CHECK_EQ(ok("\"\\u0000\"").as_string(), std::string(1, '\0'));
	CHECK_EQ(ok("\"\"").as_string(), std::string());
}

TEST(json_bad_strings) {
	CHECK(bad("\"abc"));
	CHECK(bad("\"a\nb\""));
	CHECK(bad(std::string("\"a") + '\x01' + "b\""));
	CHECK(bad("\"\\x\""));
	CHECK(bad("\"\\u12\""));
	CHECK(bad("\"\\u12G4\""));
	CHECK(bad("\"\\"));
}

TEST(json_objects_and_arrays) {
	Value v = ok("{\"a\":1,\"b\":[true,null,\"x\"],\"c\":{\"d\":2.5},\"e\":{},\"f\":[]}");
	CHECK(v.is_object());
	CHECK_EQ(v.size(), (size_t)5);
	CHECK_EQ(v.integer("a"), (int64_t)1);
	CHECK_EQ(v["b"].size(), (size_t)3);
	CHECK(v["b"].at(0).as_bool());
	CHECK(v["b"].at(1).is_null());
	CHECK_EQ(v["b"].at(2).as_string(), std::string("x"));
	CHECK_EQ(v["c"].number("d"), 2.5);
	CHECK(v["e"].is_object() && v["e"].size() == 0);
	CHECK(v["f"].is_array() && v["f"].size() == 0);
	CHECK_EQ(v.key_at(0), std::string("a"));
	CHECK_EQ(v.key_at(4), std::string("f"));
	CHECK(v.has("a") && !v.has("zz"));
	// the last duplicate wins, as in JavaScript
	CHECK_EQ(ok("{\"a\":1,\"a\":2}").integer("a"), (int64_t)2);
	CHECK_EQ(ok(" [ 1 , 2 ,3 ] ").size(), (size_t)3);
	CHECK_EQ(ok("[[],[[]]]").size(), (size_t)2);
	// a service answer shaped like jobs
	Value jobs = ok("{\"parallel\":2,\"jobs\":[{\"id\":1,\"state\":\"downloading\",\"speed\":1048576,\"name\":\"x\\u00e9\"}]}");
	CHECK_EQ(jobs["jobs"].at(0).str("state"), std::string("downloading"));
	CHECK_EQ(jobs["jobs"].at(0).integer("speed"), (int64_t)1048576);
	int count = 0;
	for (const Value &item : jobs["jobs"].items()) { (void)item; count++; }
	CHECK_EQ(count, 1);
}

TEST(json_defaults_never_throw) {
	Value v = ok("{\"s\":\"text\",\"n\":3,\"b\":true,\"a\":[1],\"o\":{},\"z\":null}");
	CHECK_EQ(v.integer("s", 9), (int64_t)9);       // string where a number is wanted
	CHECK_EQ(v.str("n", "dflt"), std::string("dflt"));
	CHECK_EQ(v.str("missing", "d"), std::string("d"));
	CHECK_EQ(v.integer("missing", 7), (int64_t)7);
	CHECK_EQ(v.number("b", 1.5), 1.5);
	CHECK(v.flag("n", true));                       // number where a bool is wanted
	CHECK(!v.flag("missing"));
	CHECK(v["missing"]["deeper"]["still"].is_null());
	CHECK(v["a"].at(5).is_null());
	CHECK(v["s"].at(0).is_null());                  // index into a string
	CHECK_EQ(v["s"].size(), (size_t)0);
	CHECK_EQ(v["a"]["key"].as_int(4), (int64_t)4);  // key into an array
	CHECK(v["z"].as_string().empty());
	CHECK(v["n"].items().empty());
	CHECK_EQ(v.key_at(99), std::string());
	CHECK(v.value_at(99).is_null());
	Value none;
	CHECK(none.is_null() && none.size() == 0 && none["a"].is_null());
}

TEST(json_depth_limit) {
	auto nested = [](int depth) { return std::string(depth, '[') + std::string(depth, ']'); };
	CHECK(parse(nested(64)).ok);
	CHECK(bad(nested(65)));
	auto objects = [](int depth) {
		std::string s;
		for (int i = 0; i < depth; i++) s += "{\"a\":";
		s += "1";
		s += std::string(depth, '}');
		return s;
	};
	CHECK(parse(objects(64)).ok);
	CHECK(bad(objects(65)));
	// far too deep must neither crash nor recurse without bound
	CHECK(bad(std::string(100000, '[')));
	ParseResult r = parse(nested(65));
	CHECK(r.error.find("deep") != std::string::npos);
}

TEST(json_malformed_documents) {
	CHECK(bad(""));
	CHECK(bad("   "));
	CHECK(bad("{"));
	CHECK(bad("[1,2"));
	CHECK(bad("[1,]"));
	CHECK(bad("{\"a\":1,}"));
	CHECK(bad("{\"a\"}"));
	CHECK(bad("{a:1}"));
	CHECK(bad("{\"a\" 1}"));
	CHECK(bad("{1:1}"));
	CHECK(bad("[1 2]"));
	CHECK(bad("tru"));
	CHECK(bad("nul"));
	CHECK(bad("truex"));
	CHECK(bad("1 2"));
	CHECK(bad("{} {}"));
	CHECK(bad("'a'"));
	CHECK(bad("<html>"));
	CHECK(bad("{\"ok\":true"));
	ParseResult r = parse("[1,@]");
	CHECK(r.error.find("byte 3") != std::string::npos);
}

TEST(json_byte_order_mark_and_whitespace) {
	CHECK_EQ(ok("\xEF\xBB\xBF{\"a\":1}").integer("a"), (int64_t)1);
	CHECK_EQ(ok("\t\r\n {\"a\" \n:\t1 }\r\n").integer("a"), (int64_t)1);
}

TEST(json_dump_roundtrip) {
	std::string text = "{\"a\":[1,2.5,\"x\\ny\",null,true],\"b\":{\"c\":\"\\u0001\"}}";
	Value v = ok(text);
	Value again = ok(v.dump());
	CHECK_EQ(again.dump(), v.dump());
	CHECK_EQ(quote("a\"b\\c\n"), std::string("\"a\\\"b\\\\c\\n\""));
}

TEST_MAIN()
