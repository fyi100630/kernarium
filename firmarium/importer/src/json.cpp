// SPDX-License-Identifier: GPL-2.0-or-later
#include "json.hpp"

#include <cstdio>
#include <cstring>
#include <limits>

#include "firmarium/importer.hpp"

namespace firmarium::json {

namespace {

void hex4(std::string &out, unsigned unit)
{
	char buf[8];
	std::snprintf(buf, sizeof buf, "\\u%04x", unit & 0xffffu);
	out += buf;
}

// One code point from UTF-8 at S[AT], advancing AT; U+FFFD for a malformed
// sequence (one byte consumed).
unsigned decodeUtf8(const std::string &s, std::size_t &at)
{
	const auto byte = [&](std::size_t n) { return static_cast<unsigned char>(s[n]); };
	const unsigned lead = byte(at);
	std::size_t length = 0;
	unsigned code = 0;
	if (lead >= 0xc2 && lead <= 0xdf) {
		length = 2;
		code = lead & 0x1f;
	} else if (lead >= 0xe0 && lead <= 0xef) {
		length = 3;
		code = lead & 0x0f;
	} else if (lead >= 0xf0 && lead <= 0xf4) {
		length = 4;
		code = lead & 0x07;
	} else {
		++at;
		return 0xfffd;
	}
	if (at + length > s.size()) {
		++at;
		return 0xfffd;
	}
	for (std::size_t n = 1; n < length; ++n) {
		const unsigned next = byte(at + n);
		if ((next & 0xc0) != 0x80) {
			++at;
			return 0xfffd;
		}
		code = (code << 6) | (next & 0x3f);
	}
	const bool overlong = (length == 3 && code < 0x800) || (length == 4 && code < 0x10000);
	if (overlong || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) {
		++at;
		return 0xfffd;
	}
	at += length;
	return code;
}

// As Python's json.dumps with ensure_ascii: every non-ASCII code point as a
// \u escape (a surrogate pair above U+FFFF).
void quote(std::string &out, const std::string &s)
{
	out.push_back('"');
	for (std::size_t at = 0; at < s.size();) {
		const auto c = static_cast<unsigned char>(s[at]);
		if (c >= 0x80) {
			const unsigned code = decodeUtf8(s, at);
			if (code >= 0x10000) {
				hex4(out, 0xd800 + ((code - 0x10000) >> 10));
				hex4(out, 0xdc00 + ((code - 0x10000) & 0x3ff));
			} else {
				hex4(out, code);
			}
			continue;
		}
		++at;
		switch (c) {
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		case '\b': out += "\\b"; break;
		case '\f': out += "\\f"; break;
		default:
			if (c < 0x20)
				hex4(out, c);
			else
				out.push_back(static_cast<char>(c));
		}
	}
	out.push_back('"');
}

void write(std::string &out, const Value &value, int depth)
{
	const std::string indent(static_cast<std::size_t>(depth + 1) * 2, ' ');
	const std::string closing(static_cast<std::size_t>(depth) * 2, ' ');
	if (std::holds_alternative<std::nullptr_t>(value.v)) {
		out += "null";
	} else if (const auto *b = std::get_if<bool>(&value.v)) {
		out += *b ? "true" : "false";
	} else if (const auto *i = std::get_if<std::int64_t>(&value.v)) {
		out += std::to_string(*i);
	} else if (const auto *u = std::get_if<std::uint64_t>(&value.v)) {
		out += std::to_string(*u);
	} else if (const auto *s = std::get_if<std::string>(&value.v)) {
		quote(out, *s);
	} else if (const auto *a = std::get_if<Array>(&value.v)) {
		if (a->empty()) {
			out += "[]";
			return;
		}
		out += "[\n";
		for (std::size_t n = 0; n < a->size(); ++n) {
			out += indent;
			write(out, (*a)[n], depth + 1);
			out += n + 1 < a->size() ? ",\n" : "\n";
		}
		out += closing + "]";
	} else if (const auto *o = std::get_if<Object>(&value.v)) {
		if (o->empty()) {
			out += "{}";
			return;
		}
		out += "{\n";
		for (std::size_t n = 0; n < o->size(); ++n) {
			out += indent;
			quote(out, (*o)[n].first);
			out += ": ";
			write(out, (*o)[n].second, depth + 1);
			out += n + 1 < o->size() ? ",\n" : "\n";
		}
		out += closing + "}";
	}
}

} // namespace

std::string dump(const Value &value)
{
	std::string out;
	write(out, value, 0);
	out.push_back('\n');
	return out;
}

namespace {

class Parser {
public:
	Parser(std::string_view text, const std::string &label) : text_(text), label_(label) {}

	Value document()
	{
		Value value = parse(0);
		space();
		if (at_ != text_.size())
			error("has text after its value");
		return value;
	}

private:
	[[noreturn]] void error(const char *what) const
	{
		throw ImportError(ErrorKind::corrupt,
			label_ + " " + what + " (byte " + std::to_string(at_) + ")");
	}

	void space()
	{
		while (at_ < text_.size() &&
		       (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r'))
			++at_;
	}

	bool take(char c)
	{
		space();
		if (at_ < text_.size() && text_[at_] == c) {
			++at_;
			return true;
		}
		return false;
	}

	void expect(char c, const char *what)
	{
		if (!take(c))
			error(what);
	}

	bool word(std::string_view w)
	{
		if (text_.substr(at_, w.size()) == w) {
			at_ += w.size();
			return true;
		}
		return false;
	}

	Value parse(int depth)
	{
		if (depth > 64)
			error("nests too deeply");
		space();
		if (at_ >= text_.size())
			error("ends inside a value");
		const char c = text_[at_];
		if (c == '{') {
			++at_;
			Object o;
			if (take('}'))
				return o;
			do {
				space();
				if (at_ >= text_.size() || text_[at_] != '"')
					error("has an object key that is not a string");
				std::string key = stringLiteral();
				expect(':', "lacks a colon after an object key");
				if (find(o, key) != nullptr)
					error("repeats an object key");
				Value v = parse(depth + 1);
				o.emplace_back(std::move(key), std::move(v));
			} while (take(','));
			expect('}', "lacks the end of an object");
			return o;
		}
		if (c == '[') {
			++at_;
			Array a;
			if (take(']'))
				return a;
			do
				a.push_back(parse(depth + 1));
			while (take(','));
			expect(']', "lacks the end of an array");
			return a;
		}
		if (c == '"')
			return stringLiteral();
		if (word("true"))
			return true;
		if (word("false"))
			return false;
		if (word("null"))
			return nullptr;
		if (c == '-' || (c >= '0' && c <= '9'))
			return number();
		error("has an unexpected character");
	}

	Value number()
	{
		const bool negative = text_[at_] == '-';
		if (negative)
			++at_;
		const std::size_t first = at_;
		std::uint64_t magnitude = 0;
		while (at_ < text_.size() && text_[at_] >= '0' && text_[at_] <= '9') {
			const auto digit = static_cast<std::uint64_t>(text_[at_] - '0');
			if (magnitude > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
				error("has an integer out of range");
			magnitude = magnitude * 10 + digit;
			++at_;
		}
		if (at_ == first || (text_[first] == '0' && at_ - first > 1))
			error("has a malformed number");
		if (at_ < text_.size() && (text_[at_] == '.' || text_[at_] == 'e' || text_[at_] == 'E'))
			error("has a number that is not an integer");
		if (!negative)
			return magnitude;
		if (magnitude > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1)
			error("has an integer out of range");
		return magnitude == 0 ? Value(std::int64_t{0})
			: Value(static_cast<std::int64_t>(0 - magnitude));
	}

	unsigned hex()
	{
		if (at_ + 4 > text_.size())
			error("ends inside a \\u escape");
		unsigned v = 0;
		for (int n = 0; n < 4; ++n) {
			const char h = text_[at_++];
			v <<= 4;
			if (h >= '0' && h <= '9')
				v |= static_cast<unsigned>(h - '0');
			else if (h >= 'a' && h <= 'f')
				v |= static_cast<unsigned>(h - 'a' + 10);
			else if (h >= 'A' && h <= 'F')
				v |= static_cast<unsigned>(h - 'A' + 10);
			else
				error("has a malformed \\u escape");
		}
		return v;
	}

	static void encode(std::string &out, unsigned code)
	{
		if (code < 0x80) {
			out.push_back(static_cast<char>(code));
		} else if (code < 0x800) {
			out.push_back(static_cast<char>(0xc0 | (code >> 6)));
			out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
		} else if (code < 0x10000) {
			out.push_back(static_cast<char>(0xe0 | (code >> 12)));
			out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
			out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
		} else {
			out.push_back(static_cast<char>(0xf0 | (code >> 18)));
			out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3f)));
			out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
			out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
		}
	}

	std::string stringLiteral()
	{
		++at_; // the opening quote
		std::string out;
		for (;;) {
			if (at_ >= text_.size())
				error("ends inside a string");
			const auto c = static_cast<unsigned char>(text_[at_++]);
			if (c == '"')
				return out;
			if (c < 0x20)
				error("has a control character in a string");
			if (c != '\\') {
				out.push_back(static_cast<char>(c));
				continue;
			}
			if (at_ >= text_.size())
				error("ends inside an escape");
			switch (text_[at_++]) {
			case '"': out.push_back('"'); break;
			case '\\': out.push_back('\\'); break;
			case '/': out.push_back('/'); break;
			case 'b': out.push_back('\b'); break;
			case 'f': out.push_back('\f'); break;
			case 'n': out.push_back('\n'); break;
			case 'r': out.push_back('\r'); break;
			case 't': out.push_back('\t'); break;
			case 'u': {
				unsigned code = hex();
				if (code >= 0xd800 && code <= 0xdbff) {
					if (!word("\\u"))
						error("has an unpaired surrogate");
					const unsigned low = hex();
					if (low < 0xdc00 || low > 0xdfff)
						error("has an unpaired surrogate");
					code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
				} else if (code >= 0xdc00 && code <= 0xdfff) {
					error("has an unpaired surrogate");
				}
				encode(out, code);
				break;
			}
			default:
				error("has an unknown escape");
			}
		}
	}

	std::string_view text_;
	const std::string &label_;
	std::size_t at_ = 0;
};

} // namespace

Value parse(std::string_view text, const std::string &label)
{
	return Parser(text, label).document();
}

const Object *object(const Value &value) { return std::get_if<Object>(&value.v); }
Object *object(Value &value) { return std::get_if<Object>(&value.v); }
const Array *array(const Value &value) { return std::get_if<Array>(&value.v); }
const std::string *string(const Value &value) { return std::get_if<std::string>(&value.v); }

std::optional<std::uint64_t> unsignedInteger(const Value &value)
{
	if (const auto *u = std::get_if<std::uint64_t>(&value.v))
		return *u;
	if (const auto *i = std::get_if<std::int64_t>(&value.v); i != nullptr && *i >= 0)
		return static_cast<std::uint64_t>(*i);
	return std::nullopt;
}

const Value *find(const Object &object, std::string_view key)
{
	for (const auto &[k, v] : object)
		if (k == key)
			return &v;
	return nullptr;
}

Value *find(Object &object, std::string_view key)
{
	for (auto &[k, v] : object)
		if (k == key)
			return &v;
	return nullptr;
}

void set(Object &object, const std::string &key, Value value)
{
	if (Value *existing = find(object, key)) {
		*existing = std::move(value);
		return;
	}
	object.emplace_back(key, std::move(value));
}

void erase(Object &object, std::string_view key)
{
	std::erase_if(object, [&](const auto &entry) { return entry.first == key; });
}

} // namespace firmarium::json
