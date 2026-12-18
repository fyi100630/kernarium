// SPDX-License-Identifier: GPL-2.0-or-later
// Block-based OTA: system.transfer.list applied to system.new.dat.
#include <sstream>

#include "images.hpp"

namespace firmarium {

namespace {

std::vector<std::uint64_t> parseRangeSet(const std::string &text)
{
	std::vector<std::uint64_t> values;
	std::stringstream ss(text);
	std::string item;
	while (std::getline(ss, item, ',')) {
		try {
			values.push_back(std::stoull(item));
		} catch (const std::exception &) {
			fail(ErrorKind::corrupt, "transfer list: bad range set " + text);
		}
	}
	if (values.empty() || values[0] != values.size() - 1 || values[0] % 2 != 0)
		fail(ErrorKind::corrupt, "transfer list: bad range set " + text);
	values.erase(values.begin());
	for (std::size_t i = 0; i < values.size(); i += 2)
		if (values[i] > values[i + 1])
			fail(ErrorKind::corrupt, "transfer list: inverted range in " + text);
	return values;
}

} // namespace

std::uint64_t applyTransferList(const std::string &transferList, Stream &newData,
	const std::filesystem::path &out, std::uint64_t reserveBytes)
{
	constexpr std::uint64_t block = 4096;
	std::stringstream lines(transferList);
	std::string line;
	std::getline(lines, line);
	int version = 0;
	try {
		version = std::stoi(line);
	} catch (const std::exception &) {
		fail(ErrorKind::badMagic, "transfer list: no version line");
	}
	if (version < 1 || version > 4)
		fail(ErrorKind::unsupported, "transfer list version " + std::to_string(version));
	std::getline(lines, line); // total blocks written
	if (version >= 2) {
		std::getline(lines, line); // stash entries
		std::getline(lines, line); // maximum stash
	}
	FileWriter writer(out, reserveBytes);
	std::vector<std::byte> buffer(1 << 20);
	std::uint64_t end = 0;
	while (std::getline(lines, line)) {
		if (line.empty())
			continue;
		std::stringstream words(line);
		std::string command, ranges;
		words >> command >> ranges;
		if (command == "new" || command == "zero" || command == "erase") {
			const std::vector<std::uint64_t> r = parseRangeSet(ranges);
			for (std::size_t i = 0; i < r.size(); i += 2) {
				const std::uint64_t from = r[i] * block, to = r[i + 1] * block;
				end = std::max(end, to);
				if (command != "new") {
					writer.zeroAt(from, to - from);
					continue;
				}
				for (std::uint64_t at = from; at < to;) {
					const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), to - at));
					newData.readExact(std::span(buffer).first(take), "OTA new data");
					writer.writeAt(at, std::span(buffer).first(take));
					at += take;
				}
			}
		} else {
			fail(ErrorKind::unsupported, "transfer list command '" + command +
					"': an incremental OTA; import a full OTA instead");
		}
	}
	writer.finish(end);
	return end;
}

} // namespace firmarium
