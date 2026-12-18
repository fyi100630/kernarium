// SPDX-License-Identifier: GPL-2.0-or-later
// A read-only EROFS reader: compact and extended inodes, flat (plain and
// inline) and compressed data. Compressed files decode LZ4, MicroLZMA,
// DEFLATE and zstd pclusters through full or compact lcluster indexes, with big pclusters and
// a tail-packed (inline) last pcluster. Fragments, deduplication, chunked
// files and extra devices are refused as unsupported.
#include <algorithm>
#include <array>
#include <cstring>

#include <lzma.h>
#include <zlib.h>
#if FIRMARIUM_HAVE_ZSTD
#include <zstd.h>
#endif

#include "bytes.hpp"
#include "codec.hpp"
#include "fs.hpp"

namespace firmarium {

namespace {

using namespace bytes;

constexpr std::uint32_t incompatZeroPadding = 0x1;
constexpr std::uint32_t incompatChunked = 0x4;
constexpr std::uint32_t incompat48bit = 0x80;

enum : unsigned { flatPlain = 0, compressedFull = 1, flatInline = 2, compressedCompact = 3, chunkBased = 4 };
enum : unsigned { lcPlain = 0, lcHead1 = 1, lcNonhead = 2, lcHead2 = 3 };

constexpr std::uint16_t adviseCompacted2b = 0x1;
constexpr std::uint16_t adviseBigPcluster1 = 0x2;
constexpr std::uint16_t adviseBigPcluster2 = 0x4;
constexpr std::uint16_t adviseInlinePcluster = 0x8;
constexpr std::uint16_t adviseInterlaced = 0x10;
constexpr std::uint16_t adviseFragment = 0x20;
constexpr std::uint16_t d0Cblkcnt = 1u << 11;

struct Inode {
	std::uint64_t position = 0; // byte offset of the inode
	unsigned layout = 0;
	std::uint16_t mode = 0;
	std::uint64_t size = 0;
	std::uint32_t rawBlock = 0;
	std::uint32_t inodeSize = 32;
	std::uint32_t xattrSize = 0;
	std::uint32_t uid = 0;
	std::uint32_t gid = 0;
};

struct Lcluster {
	unsigned type = 0;
	std::uint32_t clusterofs = 0;
	std::uint32_t pblk = 0;
	std::uint32_t delta0 = 0;
	std::uint32_t compressedBlocks = 0; // a NONHEAD's CBLKCNT, else 0
	std::uint64_t nextPackOffset = 0;
};

class Erofs final : public FileSystem {
public:
	explicit Erofs(const Reader &reader) : reader_(reader)
	{
		const std::vector<std::byte> sb = reader.read(1024, 128);
		if (le32(sb, 0) != 0xe0f5e1e2u)
			fail(ErrorKind::badMagic, reader.name() + ": not EROFS");
		blkszbits_ = u8(sb, 12);
		if (blkszbits_ < 9 || blkszbits_ > 16)
			fail(ErrorKind::corrupt, reader.name() + ": EROFS block size out of range");
		incompat_ = le32(sb, 80);
		if (incompat_ & incompat48bit)
			fail(ErrorKind::unsupported, reader.name() + ": EROFS with 48-bit layout");
		if (le16(sb, 86) != 0)
			fail(ErrorKind::unsupported, reader.name() + ": EROFS with extra devices");
		root_ = le16(sb, 14);
		metaBlock_ = le32(sb, 40);
		xattrBlock_ = le32(sb, 44);
	}

	std::string type() const override { return "erofs"; }
	std::uint64_t rootNode() const override { return root_; }

	NodeInfo info(std::uint64_t node) const override
	{
		const Inode inode = load(node);
		NodeInfo i;
		switch (inode.mode & 0xf000) {
		case 0x8000: i.type = NodeType::regular; break;
		case 0x4000: i.type = NodeType::directory; break;
		case 0xa000: i.type = NodeType::symlink; break;
		default: i.type = NodeType::other;
		}
		i.size = inode.size;
		i.mode = inode.mode & 07777;
		i.uid = inode.uid;
		i.gid = inode.gid;
		return i;
	}

	std::vector<ExtendedAttribute> attributes(std::uint64_t node) const override
	{
		const Inode inode = load(node);
		std::vector<ExtendedAttribute> out;
		if (inode.xattrSize < 12)
			return out;
		const std::vector<std::byte> body = reader_.read(inode.position + inode.inodeSize, inode.xattrSize);
		const std::size_t shared = u8(body, 4);
		if (12 + shared * 4 > body.size())
			fail(ErrorKind::corrupt, reader_.name() + ": EROFS shared xattr ids overflow the inode");
		// Shared entries live in the xattr area, addressed in 4-byte units.
		for (std::size_t n = 0; n < shared; ++n) {
			const std::uint64_t at = (static_cast<std::uint64_t>(xattrBlock_) << blkszbits_) + 4ull * le32(body, 12 + 4 * n);
			const std::vector<std::byte> head = reader_.read(at, 4);
			const std::vector<std::byte> entry = reader_.read(at, 4u + u8(head, 0) + le16(head, 2));
			appendAttribute(entry, 0, out);
		}
		std::size_t at = 12 + shared * 4;
		while (at + 4 <= body.size()) {
			const std::size_t length = 4u + u8(body, at) + le16(body, at + 2);
			if (at + length > body.size())
				fail(ErrorKind::corrupt, reader_.name() + ": EROFS inline xattr runs past the inode");
			appendAttribute(body, at, out);
			at += (length + 3) & ~std::size_t {3};
		}
		return out;
	}

	std::vector<std::byte> readNode(std::uint64_t node, std::uint64_t limit) const override
	{
		const Inode inode = load(node);
		const std::uint64_t want = std::min(inode.size, limit);
		switch (inode.layout) {
		case flatPlain: return reader_.read(static_cast<std::uint64_t>(inode.rawBlock) << blkszbits_, want);
		case flatInline: return readInline(inode, want);
		case compressedFull:
		case compressedCompact: return readCompressed(inode, want);
		default:
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS chunk-based files");
		}
	}

	std::vector<DirEntry> list(std::uint64_t directory) const override
	{
		const Inode inode = load(directory);
		if ((inode.mode & 0xf000) != 0x4000)
			return {};
		const std::vector<std::byte> data = readNode(directory, 64u << 20);
		const std::size_t block = std::size_t {1} << blkszbits_;
		std::vector<DirEntry> entries;
		for (std::size_t base = 0; base < data.size(); base += block) {
			const std::size_t end = std::min(data.size(), base + block);
			const std::span<const std::byte> b = std::span(data).subspan(base, end - base);
			if (b.size() < 12)
				break;
			const std::uint16_t firstNameoff = le16(b, 8);
			if (firstNameoff < 12 || firstNameoff % 12 != 0 || firstNameoff > b.size())
				fail(ErrorKind::corrupt, reader_.name() + ": bad EROFS directory block");
			const std::size_t count = firstNameoff / 12;
			for (std::size_t n = 0; n < count; ++n) {
				const std::uint64_t nid = le64(b, n * 12);
				const std::size_t nameoff = le16(b, n * 12 + 8);
				std::size_t nameend = n + 1 < count ? le16(b, (n + 1) * 12 + 8) : b.size();
				if (nameoff > nameend || nameend > b.size())
					fail(ErrorKind::corrupt, reader_.name() + ": bad EROFS dirent name");
				std::string name(asText(b.subspan(nameoff, nameend - nameoff)));
				if (const auto nul = name.find('\0'); nul != std::string::npos)
					name.resize(nul);
				entries.push_back({std::move(name), nid & ((1ull << 63) - 1)});
			}
		}
		return entries;
	}

private:
	void appendAttribute(std::span<const std::byte> b, std::size_t at, std::vector<ExtendedAttribute> &out) const
	{
		const std::size_t nameLength = u8(b, at);
		const unsigned index = u8(b, at + 1);
		const std::size_t valueLength = le16(b, at + 2);
		static constexpr const char *prefixes[] = {"", "user.", "system.posix_acl_access", "system.posix_acl_default",
			"trusted.", "lustre.", "security."};
		if (index & 0x80)
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS long xattr name prefixes");
		if (index >= std::size(prefixes))
			fail(ErrorKind::corrupt, reader_.name() + ": EROFS xattr name index out of range");
		ExtendedAttribute a;
		a.name = std::string(prefixes[index]) + std::string(asText(b.subspan(at + 4, nameLength)));
		a.value.assign(b.begin() + static_cast<std::ptrdiff_t>(at + 4 + nameLength),
			b.begin() + static_cast<std::ptrdiff_t>(at + 4 + nameLength + valueLength));
		out.push_back(std::move(a));
	}

	std::uint64_t blockBytes() const { return std::uint64_t {1} << blkszbits_; }

	Inode load(std::uint64_t nid) const
	{
		Inode inode;
		inode.position = (static_cast<std::uint64_t>(metaBlock_) << blkszbits_) + nid * 32;
		const std::vector<std::byte> head = reader_.read(inode.position, 32);
		const std::uint16_t format = le16(head, 0);
		const bool extended = format & 1;
		inode.layout = (format >> 1) & 7;
		const std::uint16_t icount = le16(head, 2);
		inode.xattrSize = icount == 0 ? 0 : 12 + 4u * (icount - 1);
		inode.mode = le16(head, 4);
		if (extended) {
			const std::vector<std::byte> full = reader_.read(inode.position, 64);
			inode.inodeSize = 64;
			inode.size = le64(full, 8);
			inode.rawBlock = le32(full, 16);
			inode.uid = le32(full, 24);
			inode.gid = le32(full, 28);
		} else {
			inode.inodeSize = 32;
			inode.size = le32(head, 8);
			inode.rawBlock = le32(head, 16);
			inode.uid = le16(head, 24);
			inode.gid = le16(head, 26);
		}
		if (inode.layout > chunkBased)
			fail(ErrorKind::corrupt, reader_.name() + ": unknown EROFS data layout");
		return inode;
	}

	std::vector<std::byte> readInline(const Inode &inode, std::uint64_t want) const
	{
		const std::uint64_t block = blockBytes();
		const std::uint64_t fullBlocks = inode.size / block;
		std::vector<std::byte> out(want);
		const std::uint64_t fromBlocks = std::min(want, fullBlocks * block);
		if (fromBlocks > 0)
			reader_.readAt(static_cast<std::uint64_t>(inode.rawBlock) << blkszbits_, std::span(out).first(fromBlocks));
		if (want > fromBlocks)
			reader_.readAt(inode.position + inode.inodeSize + inode.xattrSize,
				std::span(out).subspan(fromBlocks));
		return out;
	}

	// The map header and per-inode compression settings.
	struct Zmap {
		std::uint16_t advise = 0;
		unsigned algorithmHead1 = 0;
		unsigned algorithmHead2 = 0;
		unsigned lclusterbits = 12;
		std::uint32_t idataSize = 0;
		std::uint64_t indexEnd = 0; // inode + inline xattrs
	};

	Zmap zmap(const Inode &inode) const
	{
		Zmap z;
		z.indexEnd = inode.position + inode.inodeSize + inode.xattrSize;
		const std::uint64_t at = (z.indexEnd + 7) & ~std::uint64_t {7};
		const std::vector<std::byte> h = reader_.read(at, 8);
		// A fragment inode puts bit 63 in the header.
		if (u8(h, 7) & 0x80)
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS fragments");
		z.advise = le16(h, 4);
		z.algorithmHead1 = u8(h, 6) & 15;
		z.algorithmHead2 = u8(h, 6) >> 4;
		z.lclusterbits = blkszbits_ + (u8(h, 7) & 7);
		z.idataSize = le16(h, 2);
		if (z.advise & (adviseFragment | adviseInterlaced))
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS fragment or interlaced pclusters");
		if (z.lclusterbits > 14)
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS lclusters above 16 KiB");
		return z;
	}

	Lcluster loadFull(const Inode &, const Zmap &z, std::uint64_t lcn) const
	{
		const std::uint64_t pos = ((z.indexEnd + 7) & ~std::uint64_t {7}) + 8 + 8 + lcn * 8;
		const std::vector<std::byte> di = reader_.read(pos, 8);
		Lcluster m;
		m.nextPackOffset = pos + 8;
		const std::uint16_t advise = le16(di, 0);
		m.type = advise & 3;
		if (m.type == lcNonhead) {
			m.clusterofs = 1u << z.lclusterbits;
			m.delta0 = le16(di, 4);
			if (m.delta0 & d0Cblkcnt) {
				m.compressedBlocks = m.delta0 & ~d0Cblkcnt;
				m.delta0 = 1;
			}
		} else {
			m.clusterofs = le16(di, 2);
			m.pblk = le32(di, 4);
		}
		return m;
	}

	static unsigned decodeBits(unsigned lobits, std::span<const std::byte> in, unsigned pos, unsigned &type)
	{
		std::uint32_t v = 0;
		for (unsigned i = 0; i < 4 && pos / 8 + i < in.size(); ++i)
			v |= static_cast<std::uint32_t>(in[pos / 8 + i]) << (8 * i);
		v >>= (pos & 7);
		type = (v >> lobits) & 3;
		return v & ((1u << lobits) - 1);
	}

	Lcluster loadCompact(const Inode &inode, const Zmap &z, std::uint64_t lcn) const
	{
		const std::uint64_t ebase = ((z.indexEnd + 7) & ~std::uint64_t {7}) + 8;
		const std::uint64_t totalidx = (inode.size + blockBytes() - 1) >> blkszbits_;
		if (lcn >= totalidx)
			fail(ErrorKind::corrupt, reader_.name() + ": EROFS lcluster past the end");
		const unsigned initial4b = static_cast<unsigned>(((32 - ebase % 32) / 4) & 7);
		std::uint64_t compacted2b = 0;
		if ((z.advise & adviseCompacted2b) && initial4b < totalidx)
			compacted2b = ((totalidx - initial4b) / 16) * 16;
		std::uint64_t pos = ebase;
		unsigned amortizedshift = 2;
		std::uint64_t idx = lcn;
		if (idx >= initial4b) {
			pos += initial4b * 4ull;
			idx -= initial4b;
			if (idx < compacted2b) {
				amortizedshift = 1;
			} else {
				pos += compacted2b * 2;
				idx -= compacted2b;
			}
		}
		pos += idx << amortizedshift;
		unsigned vcnt = 0;
		if (amortizedshift == 2)
			vcnt = 2;
		else if (z.lclusterbits <= 12)
			vcnt = 16;
		else
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS 2-byte indexes for large lclusters");
		const std::uint64_t packBytes = static_cast<std::uint64_t>(vcnt) << amortizedshift;
		const std::uint64_t packStart = pos - (pos % packBytes);
		const std::vector<std::byte> pack = reader_.read(packStart, static_cast<std::size_t>(packBytes));
		Lcluster m;
		m.nextPackOffset = packStart + packBytes;
		const unsigned lobits = std::max(z.lclusterbits, 12u);
		const unsigned encodebits = static_cast<unsigned>((packBytes - 4) * 8 / vcnt);
		int i = static_cast<int>((pos - packStart) >> amortizedshift);
		unsigned type = 0;
		unsigned lo = decodeBits(lobits, pack, encodebits * static_cast<unsigned>(i), type);
		m.type = type;
		const bool big = z.advise & adviseBigPcluster1;
		if (type == lcNonhead) {
			m.clusterofs = 1u << z.lclusterbits;
			if (lo & d0Cblkcnt) {
				if (!big)
					fail(ErrorKind::corrupt, reader_.name() + ": EROFS CBLKCNT without big pclusters");
				m.compressedBlocks = lo & ~d0Cblkcnt;
				m.delta0 = 1;
				return m;
			}
			if (i + 1 != static_cast<int>(vcnt)) {
				m.delta0 = lo;
				return m;
			}
			// The last lcluster of a pack stores delta[1]; take delta[0]
			// from its predecessor.
			lo = decodeBits(lobits, pack, encodebits * static_cast<unsigned>(i - 1), type);
			if (type != lcNonhead)
				lo = 0;
			else if (lo & d0Cblkcnt)
				lo = 1;
			m.delta0 = lo + 1;
			return m;
		}
		m.clusterofs = lo;
		std::uint32_t nblk = 0;
		if (!big) {
			nblk = 1;
			while (i > 0) {
				--i;
				lo = decodeBits(lobits, pack, encodebits * static_cast<unsigned>(i), type);
				if (type == lcNonhead)
					i -= static_cast<int>(lo);
				if (i >= 0)
					++nblk;
			}
		} else {
			while (i > 0) {
				--i;
				lo = decodeBits(lobits, pack, encodebits * static_cast<unsigned>(i), type);
				if (type == lcNonhead) {
					if (lo & d0Cblkcnt) {
						--i;
						nblk += lo & ~d0Cblkcnt;
						continue;
					}
					if (lo <= 1)
						fail(ErrorKind::corrupt, reader_.name() + ": EROFS big pcluster with plain delta 1");
					i -= static_cast<int>(lo) - 2;
					continue;
				}
				++nblk;
			}
		}
		m.pblk = le32(pack, static_cast<std::size_t>(packBytes - 4)) + nblk;
		return m;
	}

	Lcluster loadLcluster(const Inode &inode, const Zmap &z, std::uint64_t lcn) const
	{
		Lcluster m = inode.layout == compressedCompact ? loadCompact(inode, z, lcn) : loadFull(inode, z, lcn);
		if (m.type != lcNonhead && m.clusterofs >= (1u << z.lclusterbits))
			fail(ErrorKind::corrupt, reader_.name() + ": EROFS clusterofs out of range");
		return m;
	}

	std::vector<std::byte> readCompressed(const Inode &inode, std::uint64_t want) const
	{
		const Zmap z = zmap(inode);
		const std::uint64_t lclusterSize = std::uint64_t {1} << z.lclusterbits;
		const std::uint64_t lclusters = (inode.size + lclusterSize - 1) >> z.lclusterbits;
		if (lclusters > (1u << 24))
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS file too large to read whole");
		// Every HEAD (or PLAIN) lcluster starts an extent at
		// (lcn << lclusterbits) + clusterofs.
		struct Extent {
			std::uint64_t logical;
			unsigned type;
			std::uint32_t pblk;
			std::uint32_t blocks;
		};
		std::vector<Extent> extents;
		for (std::uint64_t lcn = 0; lcn < lclusters; ++lcn) {
			const Lcluster m = loadLcluster(inode, z, lcn);
			if (m.type == lcNonhead)
				continue;
			const std::uint64_t logical = (lcn << z.lclusterbits) + m.clusterofs;
			if (logical >= inode.size)
				continue;
			std::uint32_t blocks = 1;
			const bool big = (m.type == lcHead1 && (z.advise & adviseBigPcluster1)) ||
				((m.type == lcPlain || m.type == lcHead2) && (z.advise & adviseBigPcluster2));
			if (big && ((lcn + 1) << z.lclusterbits) < inode.size) {
				const Lcluster next = loadLcluster(inode, z, lcn + 1);
				if (next.type == lcNonhead && next.compressedBlocks > 0)
					blocks = next.compressedBlocks;
			}
			extents.push_back({logical, m.type, m.pblk, blocks});
		}
		// A tail-packed file keeps its last pcluster inline, right after the
		// index pack of the file's last lcluster.
		std::uint64_t inlineOffset = 0;
		const bool tailPacked = (z.advise & adviseInlinePcluster) && z.idataSize > 0;
		if (tailPacked)
			inlineOffset = loadLcluster(inode, z, (inode.size - 1) >> z.lclusterbits).nextPackOffset;

		std::vector<std::byte> out;
		out.reserve(static_cast<std::size_t>(want));
		for (std::size_t e = 0; e < extents.size() && out.size() < want; ++e) {
			const Extent &x = extents[e];
			const std::uint64_t end = e + 1 < extents.size() ? extents[e + 1].logical : inode.size;
			if (x.logical != out.size())
				fail(ErrorKind::corrupt, reader_.name() + ": EROFS extents leave a gap");
			const std::size_t length = static_cast<std::size_t>(std::min(end, want) - x.logical);
			std::vector<std::byte> src;
			if (tailPacked && e + 1 == extents.size())
				src = reader_.read(inlineOffset, z.idataSize);
			else
				src = reader_.read(static_cast<std::uint64_t>(x.pblk) << blkszbits_, x.blocks * blockBytes());
			if (x.type == lcPlain) {
				if (src.size() < length)
					fail(ErrorKind::corrupt, reader_.name() + ": short plain EROFS pcluster");
				out.insert(out.end(), src.begin(), src.begin() + static_cast<std::ptrdiff_t>(length));
				continue;
			}
			const unsigned algorithm = x.type == lcHead1 ? z.algorithmHead1 : z.algorithmHead2;
			decodePcluster(algorithm, src, out, length);
		}
		out.resize(static_cast<std::size_t>(want));
		return out;
	}

	void decodePcluster(unsigned algorithm, std::vector<std::byte> &src, std::vector<std::byte> &out,
		std::size_t length) const
	{
		std::span<const std::byte> in(src);
		if (incompat_ & incompatZeroPadding) {
			// The compressed data sits at the end of the pcluster.
			std::size_t skip = 0;
			while (skip < in.size() && in[skip] == std::byte {0})
				++skip;
			in = in.subspan(skip);
		}
		const std::size_t before = out.size();
		if (algorithm == 0) {
			// LZ4 matches never reach before this pcluster's output.
			std::vector<std::byte> piece;
			piece.reserve(length);
			lz4DecodeBlock(in, piece, length);
			out.insert(out.end(), piece.begin(), piece.end());
		} else if (algorithm == 2) {
			out.resize(before + length);
			z_stream zs {};
			if (inflateInit2(&zs, -15) != Z_OK)
				fail(ErrorKind::io, "zlib: cannot start a decoder");
			zs.next_in = reinterpret_cast<Bytef *>(const_cast<std::byte *>(in.data()));
			zs.avail_in = static_cast<uInt>(in.size());
			zs.next_out = reinterpret_cast<Bytef *>(out.data() + before);
			zs.avail_out = static_cast<uInt>(length);
			const int rc = inflate(&zs, Z_FINISH);
			const std::size_t got = length - zs.avail_out;
			inflateEnd(&zs);
			if (rc != Z_STREAM_END && rc != Z_OK && rc != Z_BUF_ERROR)
				fail(ErrorKind::corrupt, reader_.name() + ": bad DEFLATE pcluster");
			out.resize(before + got);
		} else if (algorithm == 1) {
			// MicroLZMA: a raw LZMA1 stream whose sizes the pcluster gives.
			out.resize(before + length);
			lzma_stream ls = LZMA_STREAM_INIT;
			if (lzma_microlzma_decoder(&ls, in.size(), length, true, 8u << 20) != LZMA_OK)
				fail(ErrorKind::io, "xz: cannot start a MicroLZMA decoder");
			ls.next_in = reinterpret_cast<const uint8_t *>(in.data());
			ls.avail_in = in.size();
			ls.next_out = reinterpret_cast<uint8_t *>(out.data() + before);
			ls.avail_out = length;
			const lzma_ret rc = lzma_code(&ls, LZMA_FINISH);
			const std::size_t got = length - ls.avail_out;
			lzma_end(&ls);
			if (rc != LZMA_STREAM_END && rc != LZMA_OK)
				fail(ErrorKind::corrupt, reader_.name() + ": bad MicroLZMA pcluster");
			out.resize(before + got);
		} else if (algorithm == 3) {
#if FIRMARIUM_HAVE_ZSTD
			out.resize(before + length);
			ZSTD_DCtx *dctx = ZSTD_createDCtx();
			if (!dctx)
				fail(ErrorKind::io, "zstd: cannot start a decoder");
			ZSTD_inBuffer zin {in.data(), in.size(), 0};
			ZSTD_outBuffer zout {out.data() + before, length, 0};
			std::size_t rc = 0;
			while (zout.pos < zout.size) {
				rc = ZSTD_decompressStream(dctx, &zout, &zin);
				if (ZSTD_isError(rc) || (rc != 0 && zin.pos == zin.size && zout.pos < zout.size))
					break;
				if (rc == 0)
					break;
			}
			ZSTD_freeDCtx(dctx);
			if (ZSTD_isError(rc))
				fail(ErrorKind::corrupt, reader_.name() + ": bad zstd pcluster: " + ZSTD_getErrorName(rc));
			out.resize(before + zout.pos);
#else
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS zstd pclusters (this build has no zstd)");
#endif
		} else {
			fail(ErrorKind::unsupported, reader_.name() + ": EROFS compression algorithm " + std::to_string(algorithm));
		}
		if (out.size() - before != length)
			fail(ErrorKind::corrupt, reader_.name() + ": EROFS pcluster decodes to " +
					std::to_string(out.size() - before) + " bytes, not " + std::to_string(length));
	}

	const Reader &reader_;
	unsigned blkszbits_ = 12;
	std::uint32_t incompat_ = 0;
	std::uint64_t root_ = 0;
	std::uint32_t metaBlock_ = 0;
	std::uint32_t xattrBlock_ = 0;
};

} // namespace

std::unique_ptr<FileSystem> openErofs(const Reader &reader)
{
	auto fs = std::make_unique<Erofs>(reader);
	(void)incompatChunked;
	return fs;
}

} // namespace firmarium
