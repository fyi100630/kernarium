// SPDX-License-Identifier: GPL-2.0-or-later
// A/B OTA payload.bin (update_engine's "CrAU" format, versions 2 and later):
// a protobuf DeltaArchiveManifest decoded by hand, then the full-image
// operations REPLACE, REPLACE_BZ, REPLACE_XZ, REPLACE_ZSTD and ZERO.
#include <algorithm>
#include <array>
#include <map>
#include <optional>

#include "bytes.hpp"
#include "codec.hpp"
#include "images.hpp"

namespace firmarium {

using namespace bytes;

namespace {

// Wire-format protobuf: varints, length-delimited fields and 64/32-bit
// fixed fields; unknown fields are skipped.
class Proto {
public:
	explicit Proto(Bytes b) : b_(b) {}
	bool next(std::uint32_t &field, std::uint32_t &wire)
	{
		if (at_ >= b_.size())
			return false;
		const std::uint64_t key = varint();
		field = static_cast<std::uint32_t>(key >> 3);
		wire = static_cast<std::uint32_t>(key & 7);
		return true;
	}
	std::uint64_t varint()
	{
		std::uint64_t v = 0;
		for (int shift = 0; shift < 64; shift += 7) {
			if (at_ >= b_.size())
				fail(ErrorKind::corrupt, "payload manifest: varint runs past the end");
			const auto c = static_cast<std::uint8_t>(b_[at_++]);
			v |= static_cast<std::uint64_t>(c & 0x7f) << shift;
			if (!(c & 0x80))
				return v;
		}
		fail(ErrorKind::corrupt, "payload manifest: varint too long");
	}
	Bytes bytesField()
	{
		const std::uint64_t n = varint();
		if (n > b_.size() - at_)
			fail(ErrorKind::corrupt, "payload manifest: field runs past the end");
		const Bytes out = b_.subspan(at_, static_cast<std::size_t>(n));
		at_ += static_cast<std::size_t>(n);
		return out;
	}
	void skip(std::uint32_t wire)
	{
		switch (wire) {
		case 0: varint(); break;
		case 1: advance(8); break;
		case 2: bytesField(); break;
		case 5: advance(4); break;
		default: fail(ErrorKind::corrupt, "payload manifest: unknown wire type");
		}
	}

private:
	void advance(std::size_t n)
	{
		if (n > b_.size() - at_)
			fail(ErrorKind::corrupt, "payload manifest: field runs past the end");
		at_ += n;
	}
	Bytes b_;
	std::size_t at_ = 0;
};

enum Op : std::uint32_t {
	replace = 0,
	replaceBz = 1,
	zero = 6,
	discard = 7,
	replaceXz = 8,
	replaceZstd = 14,
};

struct Extent {
	std::uint64_t start = 0, blocks = 0;
};

struct Operation {
	std::uint32_t type = 0;
	std::uint64_t dataOffset = 0, dataLength = 0;
	std::vector<Extent> dst;
	bool hasSource = false;
};

struct Partition {
	std::string name;
	std::uint64_t size = 0;
	bool hasOld = false;
	std::vector<Operation> operations;
};

struct Manifest {
	std::uint32_t blockSize = 4096;
	std::uint32_t minorVersion = 0;
	std::vector<Partition> partitions;
	std::uint64_t dataOffset = 0;
};

Extent parseExtent(Bytes b)
{
	Proto p(b);
	Extent e;
	std::uint32_t f = 0, w = 0;
	while (p.next(f, w)) {
		if (f == 1 && w == 0)
			e.start = p.varint();
		else if (f == 2 && w == 0)
			e.blocks = p.varint();
		else
			p.skip(w);
	}
	return e;
}

Operation parseOperation(Bytes b)
{
	Proto p(b);
	Operation op;
	std::uint32_t f = 0, w = 0;
	while (p.next(f, w)) {
		if (f == 1 && w == 0)
			op.type = static_cast<std::uint32_t>(p.varint());
		else if (f == 2 && w == 0)
			op.dataOffset = p.varint();
		else if (f == 3 && w == 0)
			op.dataLength = p.varint();
		else if (f == 4 && w == 2) {
			p.bytesField();
			op.hasSource = true;
		} else if (f == 6 && w == 2)
			op.dst.push_back(parseExtent(p.bytesField()));
		else
			p.skip(w);
	}
	return op;
}

std::uint64_t parseInfoSize(Bytes b)
{
	Proto p(b);
	std::uint32_t f = 0, w = 0;
	std::uint64_t size = 0;
	while (p.next(f, w)) {
		if (f == 1 && w == 0)
			size = p.varint();
		else
			p.skip(w);
	}
	return size;
}

Partition parsePartition(Bytes b)
{
	Proto p(b);
	Partition part;
	std::uint32_t f = 0, w = 0;
	while (p.next(f, w)) {
		if (f == 1 && w == 2)
			part.name = std::string(asText(p.bytesField()));
		else if (f == 6 && w == 2) {
			p.bytesField();
			part.hasOld = true;
		} else if (f == 7 && w == 2)
			part.size = parseInfoSize(p.bytesField());
		else if (f == 8 && w == 2)
			part.operations.push_back(parseOperation(p.bytesField()));
		else
			p.skip(w);
	}
	return part;
}

Manifest readManifest(const Reader &r)
{
	const std::vector<std::byte> h = r.read(0, 24);
	if (!equals(h, 0, "CrAU"))
		fail(ErrorKind::badMagic, r.name() + ": not an update_engine payload");
	const std::uint64_t version = be64(h, 4);
	if (version < 2)
		fail(ErrorKind::unsupported, r.name() + ": payload version " + std::to_string(version));
	const std::uint64_t manifestSize = be64(h, 12);
	const std::uint32_t signatureSize = be32(h, 20);
	if (manifestSize > (256u << 20))
		fail(ErrorKind::corrupt, r.name() + ": payload manifest too large");
	const std::vector<std::byte> mb = r.read(24, static_cast<std::size_t>(manifestSize));
	Manifest m;
	m.dataOffset = 24 + manifestSize + signatureSize;
	Proto p(mb);
	std::uint32_t f = 0, w = 0;
	while (p.next(f, w)) {
		if (f == 3 && w == 0)
			m.blockSize = static_cast<std::uint32_t>(p.varint());
		else if (f == 12 && w == 0)
			m.minorVersion = static_cast<std::uint32_t>(p.varint());
		else if (f == 13 && w == 2)
			m.partitions.push_back(parsePartition(p.bytesField()));
		else
			p.skip(w);
	}
	// A full payload has minor version 0 and no operation that reads a
	// source partition.
	bool incremental = m.minorVersion != 0;
	for (const Partition &part : m.partitions) {
		incremental = incremental || part.hasOld;
		for (const Operation &op : part.operations)
			if (op.hasSource || !(op.type == replace || op.type == replaceBz || op.type == replaceXz ||
					op.type == replaceZstd || op.type == zero || op.type == discard))
				incremental = true;
	}
	if (incremental)
		fail(ErrorKind::unsupported, r.name() + ": an incremental OTA payload; import a full OTA instead");
	if (m.blockSize == 0 || m.blockSize % 512 != 0)
		fail(ErrorKind::corrupt, r.name() + ": payload block size out of range");
	return m;
}

} // namespace

bool isPayload(const Reader &reader)
{
	if (reader.size() < 24)
		return false;
	std::array<std::byte, 4> m {};
	reader.readAt(0, m);
	return equals(m, 0, "CrAU");
}

std::vector<PayloadPartition> readPayloadPartitions(const Reader &payload)
{
	std::vector<PayloadPartition> out;
	for (const Partition &p : readManifest(payload).partitions)
		out.push_back({p.name, p.size});
	return out;
}

void extractPayload(const Reader &payload, const std::function<bool(const std::string &)> &wanted,
	const std::function<std::filesystem::path(const std::string &)> &outFor, std::uint64_t reserveBytes)
{
	const Manifest m = readManifest(payload);
	std::vector<std::byte> buffer(1 << 20);
	for (const Partition &part : m.partitions) {
		if (!wanted(part.name))
			continue;
		FileWriter writer(outFor(part.name), reserveBytes);
		for (const Operation &op : part.operations) {
			std::uint64_t dstBytes = 0;
			for (const Extent &e : op.dst)
				dstBytes += e.blocks * m.blockSize;
			if (op.type == zero || op.type == discard) {
				for (const Extent &e : op.dst)
					writer.zeroAt(e.start * m.blockSize, e.blocks * m.blockSize);
				continue;
			}
			ReaderStream raw(payload, m.dataOffset + op.dataOffset, op.dataLength);
			std::unique_ptr<Stream> decoded;
			Stream *in = &raw;
			if (op.type == replaceBz)
				decoded = decompress(Compression::bzip2, raw);
			else if (op.type == replaceXz)
				decoded = decompress(Compression::xz, raw);
			else if (op.type == replaceZstd)
				decoded = decompress(Compression::zstd, raw);
			if (decoded)
				in = decoded.get();
			for (const Extent &e : op.dst) {
				std::uint64_t left = e.blocks * m.blockSize;
				std::uint64_t at = e.start * m.blockSize;
				while (left > 0) {
					const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(left, buffer.size()));
					in->readExact(std::span(buffer).first(want), "payload operation data");
					writer.writeAt(at, std::span(buffer).first(want));
					at += want;
					left -= want;
				}
			}
			(void)dstBytes;
		}
		writer.finish(std::max(part.size, writer.position()));
	}
}

} // namespace firmarium
