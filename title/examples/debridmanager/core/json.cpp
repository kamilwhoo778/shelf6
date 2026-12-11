#include "json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace dm::json {

namespace {
const Value kNull;
const std::string kEmpty;
const std::vector<Value> kNoItems;
} // namespace

// ---------- values ----------

bool Value::as_bool(bool fallback) const { return type_ == Type::Bool ? bool_ : fallback; }

double Value::as_double(double fallback) const { return type_ == Type::Number ? number_ : fallback; }

int64_t Value::as_int(int64_t fallback) const {
	if (type_ != Type::Number)
		return fallback;
	if (integral_)
		return integer_;
	// 2^63 is exactly representable; anything from there up (or NaN) does not fit
	if (!(number_ >= -9223372036854775808.0 && number_ < 9223372036854775808.0))
		return fallback;
	return static_cast<int64_t>(number_);
}

const std::string &Value::as_string() const { return type_ == Type::String ? string_ : kEmpty; }

std::string Value::as_string(const std::string &fallback) const { return type_ == Type::String ? string_ : fallback; }

const Value &Value::at(size_t index) const {
	return type_ == Type::Array && index < values_.size() ? values_[index] : kNull;
}

const std::vector<Value> &Value::items() const { return type_ == Type::Array ? values_ : kNoItems; }

bool Value::has(std::string_view key) const {
	if (type_ != Type::Object)
		return false;
	for (const std::string &k : keys_)
		if (k == key)
			return true;
	return false;
}

const Value &Value::operator[](std::string_view key) const {
	if (type_ != Type::Object)
		return kNull;
	for (size_t i = keys_.size(); i-- > 0;)
		if (keys_[i] == key)
			return values_[i];
	return kNull;
}

const std::string &Value::key_at(size_t index) const {
	return type_ == Type::Object && index < keys_.size() ? keys_[index] : kEmpty;
}

const Value &Value::value_at(size_t index) const {
	return (type_ == Type::Object || type_ == Type::Array) && index < values_.size() ? values_[index] : kNull;
}

std::string Value::str(std::string_view key, const std::string &fallback) const { return (*this)[key].as_string(fallback); }
int64_t Value::integer(std::string_view key, int64_t fallback) const { return (*this)[key].as_int(fallback); }
double Value::number(std::string_view key, double fallback) const { return (*this)[key].as_double(fallback); }
bool Value::flag(std::string_view key, bool fallback) const { return (*this)[key].as_bool(fallback); }

Value Value::make_bool(bool v) {
	Value r;
	r.type_ = Type::Bool;
	r.bool_ = v;
	return r;
}

Value Value::make_number(double v) {
	Value r;
	r.type_ = Type::Number;
	r.number_ = v;
	return r;
}

Value Value::make_integer(int64_t v) {
	Value r;
	r.type_ = Type::Number;
	r.integral_ = true;
	r.integer_ = v;
	r.number_ = static_cast<double>(v);
	return r;
}

Value Value::make_string(std::string v) {
	Value r;
	r.type_ = Type::String;
	r.string_ = std::move(v);
	return r;
}

Value Value::make_array(std::vector<Value> items) {
	Value r;
	r.type_ = Type::Array;
	r.values_ = std::move(items);
	return r;
}

Value Value::make_object(std::vector<std::string> keys, std::vector<Value> values) {
	Value r;
	r.type_ = Type::Object;
	if (keys.size() > values.size())
		keys.resize(values.size());
	if (values.size() > keys.size())
		values.resize(keys.size());
	r.keys_ = std::move(keys);
	r.values_ = std::move(values);
	return r;
}

std::string quote(std::string_view text) {
	std::string out = "\"";
	for (unsigned char c : text) {
		switch (c) {
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		case '\b': out += "\\b"; break;
		case '\f': out += "\\f"; break;
		default:
			if (c < 0x20) {
				char buf[8];
				std::snprintf(buf, sizeof buf, "\\u%04x", c);
				out += buf;
			} else {
				out += static_cast<char>(c);
			}
		}
	}
	out += '"';
	return out;
}

std::string Value::dump() const {
	switch (type_) {
	case Type::Null: return "null";
	case Type::Bool: return bool_ ? "true" : "false";
	case Type::Number: {
		if (integral_)
			return std::to_string(integer_);
		if (!std::isfinite(number_))
			return "null";
		char buf[40];
		std::snprintf(buf, sizeof buf, "%.17g", number_);
		return buf;
	}
	case Type::String: return quote(string_);
	case Type::Array: {
		std::string out = "[";
		for (size_t i = 0; i < values_.size(); i++) {
			if (i)
				out += ',';
			out += values_[i].dump();
		}
		return out + "]";
	}
	case Type::Object: {
		std::string out = "{";
		for (size_t i = 0; i < values_.size(); i++) {
			if (i)
				out += ',';
			out += quote(keys_[i]) + ":" + values_[i].dump();
		}
		return out + "}";
	}
	}
	return "null";
}

// ---------- parser ----------

class Parser {
public:
	explicit Parser(std::string_view text) : s_(text) {}

	ParseResult run() {
		ParseResult r;
		if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF && static_cast<unsigned char>(s_[1]) == 0xBB &&
		    static_cast<unsigned char>(s_[2]) == 0xBF)
			pos_ = 3;
		skip_space();
		if (!value(r.value, 0)) {
			r.value = Value();
			r.error = error_;
			return r;
		}
		skip_space();
		if (pos_ != s_.size()) {
			r.value = Value();
			r.error = describe("unexpected text after the value");
			return r;
		}
		r.ok = true;
		return r;
	}

private:
	std::string_view s_;
	size_t pos_ = 0;
	std::string error_;

	std::string describe(const char *what) const { return std::string(what) + " at byte " + std::to_string(pos_); }

	bool fail(const char *what) {
		if (error_.empty())
			error_ = describe(what);
		return false;
	}

	void skip_space() {
		while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r'))
			pos_++;
	}

	bool literal(const char *word, size_t len) {
		if (s_.compare(pos_, len, word) != 0)
			return fail("unexpected text");
		pos_ += len;
		return true;
	}

	bool value(Value &out, int depth) {
		if (pos_ >= s_.size())
			return fail("the text ends early");
		char c = s_[pos_];
		switch (c) {
		case '{': return object(out, depth + 1);
		case '[': return array(out, depth + 1);
		case '"': {
			std::string text;
			if (!string(text))
				return false;
			out = Value::make_string(std::move(text));
			return true;
		}
		case 't':
			if (!literal("true", 4))
				return false;
			out = Value::make_bool(true);
			return true;
		case 'f':
			if (!literal("false", 5))
				return false;
			out = Value::make_bool(false);
			return true;
		case 'n':
			if (!literal("null", 4))
				return false;
			out = Value();
			return true;
		default:
			if (c == '-' || (c >= '0' && c <= '9'))
				return number(out);
			return fail("unexpected character");
		}
	}

	bool number(Value &out) {
		size_t start = pos_;
		bool integral = true;
		if (s_[pos_] == '-')
			pos_++;
		if (pos_ >= s_.size())
			return fail("a number is cut short");
		if (s_[pos_] == '0') {
			pos_++;
		} else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
			while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
				pos_++;
		} else {
			return fail("a number is malformed");
		}
		if (pos_ < s_.size() && s_[pos_] == '.') {
			integral = false;
			pos_++;
			size_t digits = pos_;
			while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
				pos_++;
			if (pos_ == digits)
				return fail("a number is malformed");
		}
		if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
			integral = false;
			pos_++;
			if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-'))
				pos_++;
			size_t digits = pos_;
			while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9')
				pos_++;
			if (pos_ == digits)
				return fail("a number is malformed");
		}
		std::string text(s_.substr(start, pos_ - start));
		if (integral) {
			// Accumulate as a negative so that -2^63 fits
			bool negative = text[0] == '-';
			const char *p = text.c_str() + (negative ? 1 : 0);
			uint64_t acc = 0;
			bool fits = true;
			const uint64_t limit = negative ? (uint64_t(1) << 63) : (uint64_t(1) << 63) - 1;
			for (; *p; p++) {
				uint64_t digit = static_cast<uint64_t>(*p - '0');
				if (acc > (limit - digit) / 10) {
					fits = false;
					break;
				}
				acc = acc * 10 + digit;
			}
			if (fits) {
				int64_t v = negative ? static_cast<int64_t>(0 - acc) : static_cast<int64_t>(acc);
				out = Value::make_integer(v);
				return true;
			}
		}
		out = Value::make_number(std::strtod(text.c_str(), nullptr));
		return true;
	}

	static void put_utf8(std::string &out, uint32_t cp) {
		if (cp < 0x80) {
			out += static_cast<char>(cp);
		} else if (cp < 0x800) {
			out += static_cast<char>(0xC0 | (cp >> 6));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		} else if (cp < 0x10000) {
			out += static_cast<char>(0xE0 | (cp >> 12));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		} else {
			out += static_cast<char>(0xF0 | (cp >> 18));
			out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
	}

	bool hex4(uint32_t &out) {
		if (pos_ + 4 > s_.size())
			return fail("a \\u escape is cut short");
		uint32_t v = 0;
		for (int i = 0; i < 4; i++) {
			char c = s_[pos_ + i];
			v <<= 4;
			if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
			else return fail("a \\u escape is malformed");
		}
		pos_ += 4;
		out = v;
		return true;
	}

	bool string(std::string &out) {
		pos_++; // the opening quote
		while (true) {
			if (pos_ >= s_.size())
				return fail("a string is not closed");
			unsigned char c = static_cast<unsigned char>(s_[pos_]);
			if (c == '"') {
				pos_++;
				return true;
			}
			if (c < 0x20)
				return fail("a string holds a raw control character");
			if (c != '\\') {
				out += static_cast<char>(c);
				pos_++;
				continue;
			}
			pos_++;
			if (pos_ >= s_.size())
				return fail("a string is not closed");
			char e = s_[pos_++];
			switch (e) {
			case '"': out += '"'; break;
			case '\\': out += '\\'; break;
			case '/': out += '/'; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'n': out += '\n'; break;
			case 'r': out += '\r'; break;
			case 't': out += '\t'; break;
			case 'u': {
				uint32_t cp;
				if (!hex4(cp))
					return false;
				if (cp >= 0xD800 && cp <= 0xDBFF) {
					// A high surrogate needs its low half right behind it; otherwise it becomes U+FFFD
					uint32_t low = 0;
					if (pos_ + 1 < s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
						size_t save = pos_;
						pos_ += 2;
						if (!hex4(low))
							return false;
						if (low >= 0xDC00 && low <= 0xDFFF) {
							cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
						} else {
							pos_ = save; // the next escape is a character of its own
							cp = 0xFFFD;
						}
					} else {
						cp = 0xFFFD;
					}
				} else if (cp >= 0xDC00 && cp <= 0xDFFF) {
					cp = 0xFFFD;
				}
				put_utf8(out, cp);
				break;
			}
			default:
				pos_--;
				return fail("a string holds an unknown escape");
			}
		}
	}

	bool array(Value &out, int depth) {
		if (depth > kMaxDepth)
			return fail("the document nests too deeply");
		pos_++; // [
		std::vector<Value> items;
		skip_space();
		if (pos_ < s_.size() && s_[pos_] == ']') {
			pos_++;
			out = Value::make_array(std::move(items));
			return true;
		}
		while (true) {
			skip_space();
			items.emplace_back();
			if (!value(items.back(), depth))
				return false;
			skip_space();
			if (pos_ >= s_.size())
				return fail("an array is not closed");
			if (s_[pos_] == ',') {
				pos_++;
				continue;
			}
			if (s_[pos_] == ']') {
				pos_++;
				out = Value::make_array(std::move(items));
				return true;
			}
			return fail("an array needs a comma or a closing bracket");
		}
	}

	bool object(Value &out, int depth) {
		if (depth > kMaxDepth)
			return fail("the document nests too deeply");
		pos_++; // {
		std::vector<std::string> keys;
		std::vector<Value> values;
		skip_space();
		if (pos_ < s_.size() && s_[pos_] == '}') {
			pos_++;
			out = Value::make_object(std::move(keys), std::move(values));
			return true;
		}
		while (true) {
			skip_space();
			if (pos_ >= s_.size() || s_[pos_] != '"')
				return fail("an object needs a quoted name");
			std::string key;
			if (!string(key))
				return false;
			skip_space();
			if (pos_ >= s_.size() || s_[pos_] != ':')
				return fail("an object needs a colon after a name");
			pos_++;
			skip_space();
			values.emplace_back();
			if (!value(values.back(), depth))
				return false;
			keys.push_back(std::move(key));
			skip_space();
			if (pos_ >= s_.size())
				return fail("an object is not closed");
			if (s_[pos_] == ',') {
				pos_++;
				continue;
			}
			if (s_[pos_] == '}') {
				pos_++;
				out = Value::make_object(std::move(keys), std::move(values));
				return true;
			}
			return fail("an object needs a comma or a closing brace");
		}
	}
};

ParseResult parse(std::string_view text) { return Parser(text).run(); }

} // namespace dm::json
