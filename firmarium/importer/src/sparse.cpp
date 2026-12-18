// SPDX-License-Identifier: GPL-2.0-or-later
// Android sparse images (libsparse format 1.x).
#include <array>
#include <vector>

#include "bytes.hpp"
#include "images.hpp"

namespace firmarium {

using namespace bytes;

bool isSparseImage(const Reader &reader)
{
	if (reader.size() < 28)
		return false;
	std::array<std::byte, 4> m {};
	reader.readAt(0, m);
	return le32(m, 0) == 0xed26ff3au;
}

std::uint64_t unsparse(const Reader &sparse, const std::filesystem::path &out, std::uint64_t reserveBytes)
{
	const std::vector<std::byte> h = sparse.read(0, 28);
	if (le32(h, 0) != 0xed26ff3au)
		fail(ErrorKind::badMagic, sparse.name() + ": not a sparse image");
	if (le16(h, 4) != 1)
		fail(ErrorKind::unsupported, sparse.name() + ": sparse format major version " + std::to_string(le16(h, 4)));
	const std::uint16_t fileHeader = le16(h, 8);
	const std::uint16_t chunkHeader = le16(h, 10);
	const std::uint32_t blockSize = le32(h, 12);
	const std::uint32_t totalBlocks = le32(h, 16);
	const std::uint32_t totalChunks = le32(h, 20);
	if (fileHeader < 28 || chunkHeader < 12 || blockSize == 0 || blockSize % 4 != 0)
		fail(ErrorKind::corrupt, sparse.name() + ": sparse header fields out of range");
	FileWriter writer(out, reserveBytes);
	std::uint64_t at = fileHeader;
	std::uint64_t block = 0;
	std::vector<std::byte> buffer(1 << 20);
	for (std::uint32_t c = 0; c < totalChunks; ++c) {
		const std::vector<std::byte> ch = sparse.read(at, chunkHeader);
		const std::uint16_t type = le16(ch, 0);
		const std::uint32_t blocks = le32(ch, 4);
		const std::uint32_t total = le32(ch, 8);
		if (total < chunkHeader)
			fail(ErrorKind::corrupt, sparse.name() + ": sparse chunk smaller than its header");
		const std::uint64_t data = at + chunkHeader;
		const std::uint64_t dataSize = total - chunkHeader;
		const std::uint64_t outBytes = static_cast<std::uint64_t>(blocks) * blockSize;
		if (block + blocks > totalBlocks)
			fail(ErrorKind::corrupt, sparse.name() + ": sparse chunks exceed the image's block count");
		switch (type) {
		case 0xcac1: { // raw
			if (dataSize != outBytes)
				fail(ErrorKind::corrupt, sparse.name() + ": raw sparse chunk size mismatch");
			for (std::uint64_t done = 0; done < outBytes;) {
				const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), outBytes - done));
				sparse.readAt(data + done, std::span(buffer).first(take));
				writer.writeAt(block * blockSize + done, std::span(buffer).first(take));
				done += take;
			}
			break;
		}
		case 0xcac2: { // fill
			if (dataSize < 4)
				fail(ErrorKind::corrupt, sparse.name() + ": fill chunk without a value");
			const std::vector<std::byte> v = sparse.read(data, 4);
			if (le32(v, 0) == 0) {
				writer.zeroAt(block * blockSize, outBytes);
				break;
			}
			for (std::size_t i = 0; i < buffer.size(); ++i)
				buffer[i] = v[i % 4];
			for (std::uint64_t done = 0; done < outBytes;) {
				const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), outBytes - done));
				writer.writeAt(block * blockSize + done, std::span(buffer).first(take));
				done += take;
			}
			break;
		}
		case 0xcac3: // don't care
			writer.zeroAt(block * blockSize, outBytes);
			break;
		case 0xcac4: // CRC32 of the data so far
			break;
		default:
			fail(ErrorKind::corrupt, sparse.name() + ": unknown sparse chunk type");
		}
		if (type != 0xcac4)
			block += blocks;
		at = data + dataSize;
	}
	const std::uint64_t size = static_cast<std::uint64_t>(totalBlocks) * blockSize;
	writer.finish(size);
	return size;
}

} // namespace firmarium
