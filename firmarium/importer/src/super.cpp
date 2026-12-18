// SPDX-License-Identifier: GPL-2.0-or-later
// Dynamic partitions: the super image's LP metadata (liblp format 10.x).
#include <array>

#include "bytes.hpp"
#include "images.hpp"

namespace firmarium {

using namespace bytes;

namespace {

constexpr std::uint64_t geometryOffset = 4096;
constexpr std::uint32_t geometryMagic = 0x616c4467u;
constexpr std::uint32_t headerMagic = 0x414c5030u;
constexpr std::uint64_t sectorSize = 512;

struct Table {
	std::uint32_t offset, count, entrySize;
};

Table table(Bytes h, std::size_t at)
{
	return {le32(h, at), le32(h, at + 4), le32(h, at + 8)};
}

} // namespace

bool isSuperImage(const Reader &reader)
{
	if (reader.size() < geometryOffset + 4096)
		return false;
	std::array<std::byte, 4> m {};
	reader.readAt(geometryOffset, m);
	return le32(m, 0) == geometryMagic;
}

std::vector<LogicalPartition> readSuperPartitions(const Reader &super)
{
	const std::vector<std::byte> g = super.read(geometryOffset, 52);
	if (le32(g, 0) != geometryMagic)
		fail(ErrorKind::badMagic, super.name() + ": no LP geometry");
	const std::uint32_t metadataMax = le32(g, 40);
	if (metadataMax == 0 || metadataMax > (64u << 20))
		fail(ErrorKind::corrupt, super.name() + ": LP metadata size out of range");
	// Primary geometry, backup geometry, then slot 0's primary metadata.
	const std::uint64_t metadataOffset = geometryOffset + 2 * 4096;
	const std::vector<std::byte> h = super.read(metadataOffset, 128);
	if (le32(h, 0) != headerMagic)
		fail(ErrorKind::badMagic, super.name() + ": no LP metadata header");
	if (le16(h, 4) != 10)
		fail(ErrorKind::unsupported, super.name() + ": LP metadata major version " + std::to_string(le16(h, 4)));
	const std::uint32_t headerSize = le32(h, 8);
	const std::uint32_t tablesSize = le32(h, 44);
	if (headerSize < 128 || headerSize > metadataMax || tablesSize > metadataMax)
		fail(ErrorKind::corrupt, super.name() + ": LP header sizes out of range");
	const Table partitions = table(h, 80);
	const Table extents = table(h, 92);
	if (partitions.entrySize < 52 || extents.entrySize < 24)
		fail(ErrorKind::corrupt, super.name() + ": LP table entries too small");
	const std::vector<std::byte> tables = super.read(metadataOffset + headerSize, tablesSize);
	auto entry = [&](const Table &t, std::uint32_t i, std::size_t width) {
		const std::uint64_t at = static_cast<std::uint64_t>(t.offset) + static_cast<std::uint64_t>(i) * t.entrySize;
		if (at + width > tables.size())
			fail(ErrorKind::corrupt, super.name() + ": LP table entry past the tables");
		return std::span<const std::byte>(tables).subspan(static_cast<std::size_t>(at), width);
	};
	std::vector<LogicalPartition> out;
	for (std::uint32_t p = 0; p < partitions.count; ++p) {
		const auto e = entry(partitions, p, 52);
		LogicalPartition lp;
		lp.name = cstr(e, 0, 36);
		const std::uint32_t first = le32(e, 40);
		const std::uint32_t count = le32(e, 44);
		for (std::uint32_t x = 0; x < count; ++x) {
			const auto ex = entry(extents, first + x, 24);
			const std::uint64_t sectors = le64(ex, 0);
			const std::uint32_t target = le32(ex, 8);
			if (target > 1)
				fail(ErrorKind::unsupported, super.name() + ": LP extent target type " + std::to_string(target));
			if (le32(ex, 20) != 0)
				fail(ErrorKind::unsupported, super.name() + ": LP partition spans another block device");
			lp.extents.push_back({sectors, target == 1, le64(ex, 12)});
			lp.size += sectors * sectorSize;
		}
		out.push_back(std::move(lp));
	}
	return out;
}

void extractLogicalPartition(const Reader &super, const LogicalPartition &partition,
	const std::filesystem::path &out, std::uint64_t reserveBytes)
{
	FileWriter writer(out, reserveBytes);
	std::vector<std::byte> buffer(1 << 20);
	std::uint64_t at = 0;
	for (const auto &x : partition.extents) {
		const std::uint64_t bytes = x.sectors * sectorSize;
		if (x.zero) {
			writer.zeroAt(at, bytes);
		} else {
			for (std::uint64_t done = 0; done < bytes;) {
				const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), bytes - done));
				super.readAt(x.sector * sectorSize + done, std::span(buffer).first(take));
				writer.writeAt(at + done, std::span(buffer).first(take));
				done += take;
			}
		}
		at += bytes;
	}
	writer.finish(at);
}

} // namespace firmarium
