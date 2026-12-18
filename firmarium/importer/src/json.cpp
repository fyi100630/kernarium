// SPDX-License-Identifier: GPL-2.0-or-later
#include "json.hpp"

#include <cstdio>

namespace firmarium::json {

namespace {

void quote(std::string &out, const std::string &s)
{
	out.push_back('"');
	for (const char ch : s) {
		const auto c = static_cast<unsigned char>(ch);
		switch (c) {
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if (c < 0x20) {
				char buf[8];
				std::snprintf(buf, sizeof buf, "\\u%04x", c);
				out += buf;
			} else {
				out.push_back(ch);
			}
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

} // namespace firmarium::json
