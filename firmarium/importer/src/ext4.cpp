// SPDX-License-Identifier: GPL-2.0-or-later
// A read-only ext2/3/4 reader: extents and block maps, linear and hashed
// directories (read linearly), fast and inline symlinks.
#include <algorithm>
#include <array>

#include "bytes.hpp"
#include "fs.hpp"

namespace firmarium {

namespace {

using namespace bytes;

constexpr std::uint32_t incompat64bit = 0x80;
constexpr std::uint32_t flagExtents = 0x80000;
constexpr std::uint32_t flagInlineData = 0x10000000;

class Ext4 final : public FileSystem {
public:
	explicit Ext4(const Reader &reader) : reader_(reader)
	{
		const std::vector<std::byte> sb = reader.read(1024, 1024);
		if (le16(sb, 56) != 0xef53u)
			fail(ErrorKind::badMagic, reader.name() + ": not ext4");
		const std::uint32_t logBlock = le32(sb, 24);
		if (logBlock > 6)
			fail(ErrorKind::corrupt, reader.name() + ": ext4 block size out of range");
		blockSize_ = 1024u << logBlock;
		inodesPerGroup_ = le32(sb, 40);
		const std::uint32_t rev = le32(sb, 76);
		inodeSize_ = rev >= 1 ? le16(sb, 88) : 128;
		incompat_ = le32(sb, 96);
		const std::uint32_t firstDataBlock = le32(sb, 20);
		descSize_ = (incompat_ & incompat64bit) ? std::max<std::uint32_t>(le16(sb, 254), 32) : 32;
		const std::uint64_t blocks = le32(sb, 4) |
			((incompat_ & incompat64bit) ? static_cast<std::uint64_t>(le32(sb, 0x150)) << 32 : 0);
		const std::uint32_t blocksPerGroup = le32(sb, 32);
		if (inodesPerGroup_ == 0 || blocksPerGroup == 0 || inodeSize_ < 128 || inodeSize_ > blockSize_)
			fail(ErrorKind::corrupt, reader.name() + ": ext4 superblock fields out of range");
		groups_ = static_cast<std::uint32_t>((blocks - firstDataBlock + blocksPerGroup - 1) / blocksPerGroup);
		gdtOffset_ = static_cast<std::uint64_t>(firstDataBlock + 1) * blockSize_;
	}

	std::string type() const override { return "ext4"; }
	std::uint64_t rootNode() const override { return 2; }

	NodeInfo info(std::uint64_t node) const override
	{
		const std::vector<std::byte> inode = readInode(node);
		NodeInfo i;
		const std::uint16_t mode = le16(inode, 0);
		switch (mode & 0xf000) {
		case 0x8000: i.type = NodeType::regular; break;
		case 0x4000: i.type = NodeType::directory; break;
		case 0xa000: i.type = NodeType::symlink; break;
		default: i.type = NodeType::other;
		}
		i.size = le32(inode, 4) | (static_cast<std::uint64_t>(le32(inode, 0x6c)) << 32);
		i.mode = mode & 07777;
		i.uid = le16(inode, 2) | (static_cast<std::uint32_t>(le16(inode, 0x78)) << 16);
		i.gid = le16(inode, 0x18) | (static_cast<std::uint32_t>(le16(inode, 0x7a)) << 16);
		return i;
	}

	std::vector<std::byte> readNode(std::uint64_t node, std::uint64_t limit) const override
	{
		const std::vector<std::byte> inode = readInode(node);
		const std::uint64_t size = le32(inode, 4) | (static_cast<std::uint64_t>(le32(inode, 0x6c)) << 32);
		const std::uint64_t want = std::min(size, limit);
		const std::uint32_t flags = le32(inode, 0x20);
		const std::uint16_t mode = le16(inode, 0);
		std::vector<std::byte> out;
		const bool fastSymlink = (mode & 0xf000) == 0xa000 && size < 60 && !(flags & flagExtents) &&
			le32(inode, 0x1c) == 0;
		if (fastSymlink || (flags & flagInlineData)) {
			if (want > 60)
				fail(ErrorKind::unsupported, reader_.name() + ": inline data beyond the inode is not supported");
			out.assign(inode.begin() + 0x28, inode.begin() + 0x28 + static_cast<std::ptrdiff_t>(want));
			return out;
		}
		out.resize(want);
		const std::uint64_t blocks = (want + blockSize_ - 1) / blockSize_;
		std::vector<std::byte> buffer(blockSize_);
		for (std::uint64_t logical = 0; logical < blocks; ++logical) {
			const std::uint64_t physical = mapBlock(inode, logical);
			const std::uint64_t at = logical * blockSize_;
			const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(blockSize_, want - at));
			if (physical == 0)
				continue; // a hole reads as zeros
			reader_.readAt(physical * blockSize_, std::span(out).subspan(at, take));
		}
		return out;
	}

	std::vector<DirEntry> list(std::uint64_t directory) const override
	{
		const NodeInfo i = info(directory);
		if (i.type != NodeType::directory)
			return {};
		const std::vector<std::byte> data = readNode(directory, 64u << 20);
		std::vector<DirEntry> entries;
		std::size_t at = 0;
		while (at + 8 <= data.size()) {
			const std::uint32_t inode = le32(data, at);
			const std::uint16_t recLen = le16(data, at + 4);
			const std::uint8_t nameLen = u8(data, at + 6);
			if (recLen < 8 || at + recLen > data.size())
				break; // the rest of this block is not a record list
			if (inode != 0 && nameLen > 0 && 8u + nameLen <= recLen)
				entries.push_back({std::string(asText(std::span(data).subspan(at + 8, nameLen))), inode});
			at += recLen;
		}
		return entries;
	}

private:
	std::vector<std::byte> readInode(std::uint64_t node) const
	{
		if (node == 0)
			fail(ErrorKind::corrupt, reader_.name() + ": inode 0");
		const std::uint64_t group = (node - 1) / inodesPerGroup_;
		const std::uint64_t index = (node - 1) % inodesPerGroup_;
		if (group >= groups_)
			fail(ErrorKind::corrupt, reader_.name() + ": inode number past the last group");
		const std::vector<std::byte> desc = reader_.read(gdtOffset_ + group * descSize_, descSize_);
		std::uint64_t table = le32(desc, 8);
		if (descSize_ >= 64)
			table |= static_cast<std::uint64_t>(le32(desc, 0x28)) << 32;
		std::vector<std::byte> inode = reader_.read(table * blockSize_ + index * inodeSize_, inodeSize_);
		if (inode.size() < 0x80)
			fail(ErrorKind::corrupt, reader_.name() + ": short inode");
		return inode;
	}

	std::uint64_t mapBlock(const std::vector<std::byte> &inode, std::uint64_t logical) const
	{
		if (le32(inode, 0x20) & flagExtents)
			return mapExtent(std::span(inode).subspan(0x28, 60), logical, 0);
		return mapIndirect(inode, logical);
	}

	std::uint64_t mapExtent(std::span<const std::byte> node, std::uint64_t logical, int depthSeen) const
	{
		if (le16(node, 0) != 0xf30a || depthSeen > 8)
			fail(ErrorKind::corrupt, reader_.name() + ": bad extent header");
		const std::uint16_t entries = le16(node, 2);
		const std::uint16_t depth = le16(node, 6);
		if (12u + entries * 12u > node.size())
			fail(ErrorKind::corrupt, reader_.name() + ": extent entries overflow their node");
		if (depth == 0) {
			for (std::uint16_t e = 0; e < entries; ++e) {
				const std::size_t at = 12 + e * 12u;
				const std::uint32_t first = le32(node, at);
				std::uint32_t length = le16(node, at + 4);
				const bool unwritten = length > 32768;
				if (unwritten)
					length -= 32768;
				const std::uint64_t start = (static_cast<std::uint64_t>(le16(node, at + 6)) << 32) | le32(node, at + 8);
				if (logical >= first && logical < static_cast<std::uint64_t>(first) + length)
					return unwritten ? 0 : start + (logical - first);
			}
			return 0;
		}
		std::uint64_t child = 0;
		bool found = false;
		for (std::uint16_t e = 0; e < entries; ++e) {
			const std::size_t at = 12 + e * 12u;
			if (le32(node, at) > logical)
				break;
			child = (static_cast<std::uint64_t>(le16(node, at + 8)) << 32) | le32(node, at + 4);
			found = true;
		}
		if (!found)
			return 0;
		const std::vector<std::byte> block = reader_.read(child * blockSize_, blockSize_);
		return mapExtent(block, logical, depthSeen + 1);
	}

	std::uint64_t mapIndirect(const std::vector<std::byte> &inode, std::uint64_t logical) const
	{
		const std::uint64_t per = blockSize_ / 4;
		auto slot = [&](int i) { return static_cast<std::uint64_t>(le32(inode, 0x28 + 4 * i)); };
		auto follow = [&](std::uint64_t block, std::uint64_t index) -> std::uint64_t {
			if (block == 0)
				return 0;
			std::array<std::byte, 4> b {};
			reader_.readAt(block * blockSize_ + index * 4, b);
			return le32(b, 0);
		};
		if (logical < 12)
			return slot(static_cast<int>(logical));
		logical -= 12;
		if (logical < per)
			return follow(slot(12), logical);
		logical -= per;
		if (logical < per * per)
			return follow(follow(slot(13), logical / per), logical % per);
		logical -= per * per;
		return follow(follow(follow(slot(14), logical / (per * per)), (logical / per) % per), logical % per);
	}

	const Reader &reader_;
	std::uint32_t blockSize_ = 4096;
	std::uint32_t inodesPerGroup_ = 0;
	std::uint32_t inodeSize_ = 256;
	std::uint32_t incompat_ = 0;
	std::uint32_t descSize_ = 32;
	std::uint32_t groups_ = 0;
	std::uint64_t gdtOffset_ = 0;
};

} // namespace

std::unique_ptr<FileSystem> openExt4(const Reader &reader)
{
	return std::make_unique<Ext4>(reader);
}

} // namespace firmarium
