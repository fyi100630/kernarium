// SPDX-License-Identifier: GPL-2.0-or-later
// POSIX ustar, GNU and pax tar streams.
#include <array>
#include <string>

#include "archive.hpp"
#include "bytes.hpp"

namespace firmarium {

using namespace bytes;

namespace {

bool checksumOk(Bytes h)
{
	unsigned sum = 0;
	for (std::size_t i = 0; i < 512; ++i)
		sum += (i >= 148 && i < 156) ? ' ' : static_cast<unsigned>(h[i]);
	const std::string field = cstr(h, 148, 8);
	try {
		return !field.empty() && std::stoul(field, nullptr, 8) == sum;
	} catch (const std::exception &) {
		return false;
	}
}

std::uint64_t number(Bytes h, std::size_t off, std::size_t width)
{
	if (static_cast<unsigned>(h[off]) & 0x80) { // base-256
		std::uint64_t v = static_cast<unsigned>(h[off]) & 0x7f;
		for (std::size_t i = 1; i < width; ++i)
			v = (v << 8) | static_cast<unsigned>(h[off + i]);
		return v;
	}
	std::uint64_t v = 0;
	for (std::size_t i = 0; i < width; ++i) {
		const char c = static_cast<char>(h[off + i]);
		if (c >= '0' && c <= '7')
			v = v * 8 + static_cast<unsigned>(c - '0');
		else if (c != ' ' && c != '\0')
			fail(ErrorKind::corrupt, "tar: bad number field");
	}
	return v;
}

bool allZero(Bytes b)
{
	for (const std::byte x : b)
		if (x != std::byte {0})
			return false;
	return true;
}

std::string paxValue(const std::string &records, const std::string &key)
{
	std::size_t at = 0;
	while (at < records.size()) {
		const std::size_t space = records.find(' ', at);
		if (space == std::string::npos)
			break;
		const std::size_t length = std::stoul(records.substr(at, space - at));
		if (length == 0 || at + length > records.size())
			break;
		const std::string record = records.substr(space + 1, at + length - space - 2);
		const std::size_t eq = record.find('=');
		if (eq != std::string::npos && record.substr(0, eq) == key)
			return record.substr(eq + 1);
		at += length;
	}
	return {};
}

} // namespace

bool isTar(std::span<const std::byte> b)
{
	return b.size() >= 512 && (equals(b, 257, "ustar") || checksumOk(b.first(512)));
}

void walkTar(Stream &tar, const std::function<void(const TarEntry &, Stream &)> &visit)
{
	std::array<std::byte, 512> h {};
	std::string longName;
	std::string paxPath;
	std::uint64_t paxSize = 0;
	bool havePaxSize = false;
	for (;;) {
		std::size_t got = 0;
		while (got < h.size()) {
			const std::size_t n = tar.read(std::span(h).subspan(got));
			if (n == 0)
				break;
			got += n;
		}
		if (got == 0)
			return; // a stream that ends after a whole entry
		if (got < h.size())
			return; // trailing bytes such as an Odin md5 line
		if (allZero(h) || !checksumOk(h))
			return;
		const char type = static_cast<char>(h[156]);
		std::uint64_t size = number(h, 124, 12);
		if (havePaxSize && type != 'x' && type != 'g')
			size = paxSize;
		std::string name = cstr(h, 0, 100);
		if (equals(h, 257, "ustar")) {
			const std::string prefix = cstr(h, 345, 155);
			if (!prefix.empty())
				name = prefix + "/" + name;
		}
		if (!longName.empty()) {
			name = longName;
			longName.clear();
		}
		if (!paxPath.empty() && type != 'x' && type != 'g') {
			name = paxPath;
			paxPath.clear();
		}
		const std::uint64_t padded = (size + 511) / 512 * 512;
		if (type == 'L' || type == 'x') {
			if (size > (1u << 20))
				fail(ErrorKind::corrupt, "tar: oversized extended header");
			std::vector<std::byte> data(static_cast<std::size_t>(size));
			tar.readExact(data, "tar extended header");
			tar.skip(padded - size, "tar padding");
			const std::string text(asText(data));
			if (type == 'L') {
				longName = text.substr(0, text.find('\0'));
			} else {
				paxPath = paxValue(text, "path");
				const std::string s = paxValue(text, "size");
				havePaxSize = !s.empty();
				paxSize = havePaxSize ? std::stoull(s) : 0;
			}
			continue;
		}
		havePaxSize = false;
		TarEntry entry {name, size, type == '0' || type == '\0' || type == '7'};
		LimitedStream body(tar, size);
		visit(entry, body);
		body.skip(body.remaining(), "tar entry");
		tar.skip(padded - size, "tar padding");
	}
}

} // namespace firmarium
