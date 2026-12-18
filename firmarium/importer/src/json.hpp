// SPDX-License-Identifier: GPL-2.0-or-later
// A minimal JSON value and pretty printer for the bundle manifest.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace firmarium::json {

struct Value;
using Object = std::vector<std::pair<std::string, Value>>; // keeps key order
using Array = std::vector<Value>;

struct Value {
	std::variant<std::nullptr_t, bool, std::int64_t, std::uint64_t, std::string, Array, Object> v;
	Value() : v(nullptr) {}
	Value(std::nullptr_t) : v(nullptr) {}
	Value(bool b) : v(b) {}
	Value(int i) : v(static_cast<std::int64_t>(i)) {}
	Value(std::int64_t i) : v(i) {}
	Value(std::uint64_t u) : v(u) {}
	Value(const char *s) : v(std::string(s)) {}
	Value(std::string s) : v(std::move(s)) {}
	Value(Array a) : v(std::move(a)) {}
	Value(Object o) : v(std::move(o)) {}
};

std::string dump(const Value &value);

} // namespace firmarium::json
