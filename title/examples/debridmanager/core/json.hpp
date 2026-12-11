// A small JSON reader for the service's answers. Plain C++, no kit or Vulkan includes, and no exceptions:
// parse() returns an error text, and every accessor returns a default for a missing key or a wrong type.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dm::json {

inline constexpr int kMaxDepth = 64; // nested arrays and objects deeper than this are refused

enum class Type { Null, Bool, Number, String, Array, Object };

class Value {
public:
	Value() = default;

	Type type() const { return type_; }
	bool is_null() const { return type_ == Type::Null; }
	bool is_bool() const { return type_ == Type::Bool; }
	bool is_number() const { return type_ == Type::Number; }
	bool is_string() const { return type_ == Type::String; }
	bool is_array() const { return type_ == Type::Array; }
	bool is_object() const { return type_ == Type::Object; }
	// The number was written without a fraction or exponent and fits an int64
	bool is_integer() const { return type_ == Type::Number && integral_; }

	// Scalars: the fallback when this is not that type. as_int truncates a fractional number
	// and gives the fallback when it does not fit an int64.
	bool as_bool(bool fallback = false) const;
	double as_double(double fallback = 0.0) const;
	int64_t as_int(int64_t fallback = 0) const;
	const std::string &as_string() const; // empty when this is not a string
	std::string as_string(const std::string &fallback) const;

	// Arrays: size() is the number of items, objects: the number of members, others: 0.
	size_t size() const { return type_ == Type::Array || type_ == Type::Object ? values_.size() : 0; }
	const Value &at(size_t index) const; // null value when out of range or not an array
	const std::vector<Value> &items() const; // an array's items; empty for anything else

	// Objects: a member by name (the last one wins when a name repeats), null when absent
	bool has(std::string_view key) const;
	const Value &operator[](std::string_view key) const;
	const Value &operator[](const char *key) const { return (*this)[std::string_view(key)]; }
	const std::string &key_at(size_t index) const; // member names in document order
	const Value &value_at(size_t index) const;

	// Shortcuts for members: member(key).as_x(fallback)
	std::string str(std::string_view key, const std::string &fallback = std::string()) const;
	int64_t integer(std::string_view key, int64_t fallback = 0) const;
	double number(std::string_view key, double fallback = 0.0) const;
	bool flag(std::string_view key, bool fallback = false) const;

	// The value written as JSON text (used by tests and logs)
	std::string dump() const;

	static Value make_null() { return Value(); }
	static Value make_bool(bool v);
	static Value make_number(double v);
	static Value make_integer(int64_t v);
	static Value make_string(std::string v);
	static Value make_array(std::vector<Value> items);
	static Value make_object(std::vector<std::string> keys, std::vector<Value> values);

private:
	friend class Parser;
	Type type_ = Type::Null;
	bool bool_ = false;
	bool integral_ = false;
	double number_ = 0.0;
	int64_t integer_ = 0;
	std::string string_;
	std::vector<std::string> keys_; // objects only, parallel to values_
	std::vector<Value> values_;
};

struct ParseResult {
	bool ok = false;
	Value value;
	std::string error; // empty when ok; says what is wrong and where
};

// Parses a whole document: one value, then nothing but white space. A UTF-8 byte order mark is skipped.
ParseResult parse(std::string_view text);

// The text as a quoted JSON string
std::string quote(std::string_view text);

} // namespace dm::json
