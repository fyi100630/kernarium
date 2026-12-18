// SPDX-License-Identifier: GPL-2.0-or-later
// Little- and big-endian field access on byte buffers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

namespace firmarium::bytes {

using Bytes = std::span<const std::byte>;

inline std::uint8_t u8(Bytes b, std::size_t off) { return static_cast<std::uint8_t>(b[off]); }

inline std::uint16_t le16(Bytes b, std::size_t off)
{
	return static_cast<std::uint16_t>(u8(b, off) | (u8(b, off + 1) << 8));
}

inline std::uint32_t le32(Bytes b, std::size_t off)
{
	return static_cast<std::uint32_t>(le16(b, off)) |
		(static_cast<std::uint32_t>(le16(b, off + 2)) << 16);
}

inline std::uint64_t le64(Bytes b, std::size_t off)
{
	return static_cast<std::uint64_t>(le32(b, off)) |
		(static_cast<std::uint64_t>(le32(b, off + 4)) << 32);
}

inline std::uint32_t be32(Bytes b, std::size_t off)
{
	return (static_cast<std::uint32_t>(u8(b, off)) << 24) |
		(static_cast<std::uint32_t>(u8(b, off + 1)) << 16) |
		(static_cast<std::uint32_t>(u8(b, off + 2)) << 8) |
		static_cast<std::uint32_t>(u8(b, off + 3));
}

inline std::uint64_t be64(Bytes b, std::size_t off)
{
	return (static_cast<std::uint64_t>(be32(b, off)) << 32) | be32(b, off + 4);
}

// A NUL-terminated or full-width string field.
inline std::string cstr(Bytes b, std::size_t off, std::size_t width)
{
	std::string out;
	for (std::size_t i = 0; i < width && off + i < b.size(); ++i) {
		const char c = static_cast<char>(b[off + i]);
		if (c == '\0')
			break;
		out.push_back(c);
	}
	return out;
}

inline bool equals(Bytes b, std::size_t off, std::string_view text)
{
	if (off + text.size() > b.size())
		return false;
	return std::memcmp(b.data() + off, text.data(), text.size()) == 0;
}

inline std::string_view asText(Bytes b)
{
	return {reinterpret_cast<const char *>(b.data()), b.size()};
}

} // namespace firmarium::bytes
