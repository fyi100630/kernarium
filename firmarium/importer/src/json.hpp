// SPDX-License-Identifier: GPL-2.0-or-later
// A minimal JSON value, parser and pretty printer: the bundle manifest and
// the release files the Path T assembler reads and writes. The printer's
// output is Python's json.dumps(value, indent=2) plus a newline.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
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

// Parse TEXT (UTF-8, integers only: a fraction or exponent is refused).
// Throws ImportError(corrupt) naming LABEL.
Value parse(std::string_view text, const std::string &label);

// Accessors; null when VALUE is not of the kind or KEY is absent.
const Object *object(const Value &value);
Object *object(Value &value);
const Array *array(const Value &value);
const std::string *string(const Value &value);
std::optional<std::uint64_t> unsignedInteger(const Value &value);
const Value *find(const Object &object, std::string_view key);
Value *find(Object &object, std::string_view key);
// Set KEY (replacing it in place, or appending it), and erase KEY.
void set(Object &object, const std::string &key, Value value);
void erase(Object &object, std::string_view key);

} // namespace firmarium::json
