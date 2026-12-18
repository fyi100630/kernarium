// SPDX-License-Identifier: GPL-2.0-or-later
// Unit tests of the importer's formats on images built in memory: each case
// is one CTest, named by the first argument.
#include <bzlib.h>
#include <lzma.h>
#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "analyze.hpp"
#include "archive.hpp"
#include "bytes.hpp"
#include "codec.hpp"
#include "firmarium/importer.h"
#include "firmarium/importer.hpp"
#include "images.hpp"
#include "io.hpp"
#include "json.hpp"
#include "require/require.hpp"
#include "sha256.hpp"

namespace {

using namespace firmarium;
using uml::testing::require;
using Buffer = std::vector<std::byte>;
namespace fsys = std::filesystem;

// --- building blocks -------------------------------------------------------

void put8(Buffer &b, unsigned v) { b.push_back(static_cast<std::byte>(v & 0xff)); }
void put16(Buffer &b, unsigned v)
{
	put8(b, v);
	put8(b, v >> 8);
}
void put32(Buffer &b, std::uint64_t v)
{
	put16(b, static_cast<unsigned>(v & 0xffff));
	put16(b, static_cast<unsigned>((v >> 16) & 0xffff));
}
void put64(Buffer &b, std::uint64_t v)
{
	put32(b, v & 0xffffffffu);
	put32(b, v >> 32);
}
void putBe32(Buffer &b, std::uint64_t v)
{
	for (int s = 24; s >= 0; s -= 8)
		put8(b, static_cast<unsigned>(v >> s));
}
void putBe64(Buffer &b, std::uint64_t v)
{
	putBe32(b, v >> 32);
	putBe32(b, v & 0xffffffffu);
}
void putText(Buffer &b, std::string_view s)
{
	for (const char c : s)
		put8(b, static_cast<unsigned char>(c));
}
void putZeros(Buffer &b, std::size_t n) { b.insert(b.end(), n, std::byte {0}); }
void padTo(Buffer &b, std::size_t n)
{
	if (b.size() < n)
		putZeros(b, n - b.size());
}
Buffer text(std::string_view s)
{
	Buffer b;
	putText(b, s);
	return b;
}
Buffer pattern(std::size_t n, unsigned seed)
{
	Buffer b(n);
	std::uint32_t x = seed * 2654435761u + 1;
	for (auto &c : b) {
		x = x * 1103515245u + 12345u;
		c = static_cast<std::byte>(x >> 16);
	}
	return b;
}

// A scratch directory below the test's build-tree scratch root.
class Scratch {
public:
	Scratch()
	{
		const char *root = std::getenv("UML_TEST_SCRATCH_DIRECTORY");
		path_ = fsys::path(root ? root : "test-scratch") / "case";
		std::error_code ec;
		fsys::remove_all(path_, ec);
		fsys::create_directories(path_);
	}
	~Scratch()
	{
		std::error_code ec;
		fsys::remove_all(path_, ec);
	}
	Scratch(const Scratch &) = delete;
	Scratch &operator=(const Scratch &) = delete;
	fsys::path operator/(const std::string &name) const { return path_ / name; }
	void write(const std::string &name, const Buffer &data) const
	{
		FileWriter w(path_ / name, 0);
		w.write(data);
		w.finish(data.size());
	}

private:
	fsys::path path_;
};

Buffer readAll(const fsys::path &p)
{
	FileReader r(p);
	return r.read(0, static_cast<std::size_t>(r.size()));
}

Buffer drain(Stream &s)
{
	Buffer out, buf(4096);
	for (std::size_t n; (n = s.read(buf)) > 0;)
		out.insert(out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
	return out;
}

template <class F> ErrorKind errorOf(F &&f)
{
	try {
		f();
	} catch (const ImportError &e) {
		return e.kind();
	}
	uml::testing::fail("expected an ImportError");
}

Buffer zlibCompress(const Buffer &in, int windowBits)
{
	z_stream z {};
	require(deflateInit2(&z, 6, Z_DEFLATED, windowBits, 8, Z_DEFAULT_STRATEGY) == Z_OK);
	Buffer out(deflateBound(&z, in.size()) + 64);
	z.next_in = reinterpret_cast<Bytef *>(const_cast<std::byte *>(in.data()));
	z.avail_in = static_cast<uInt>(in.size());
	z.next_out = reinterpret_cast<Bytef *>(out.data());
	z.avail_out = static_cast<uInt>(out.size());
	require(deflate(&z, Z_FINISH) == Z_STREAM_END);
	out.resize(z.total_out);
	deflateEnd(&z);
	return out;
}

Buffer xzCompress(const Buffer &in)
{
	Buffer out(in.size() + 1024);
	std::size_t pos = 0;
	require(lzma_easy_buffer_encode(6, LZMA_CHECK_CRC64, nullptr, reinterpret_cast<const uint8_t *>(in.data()),
			in.size(), reinterpret_cast<uint8_t *>(out.data()), &pos, out.size()) == LZMA_OK);
	out.resize(pos);
	return out;
}

Buffer bzip2Compress(const Buffer &in)
{
	Buffer out(in.size() + in.size() / 100 + 1024);
	unsigned size = static_cast<unsigned>(out.size());
	require(BZ2_bzBuffToBuffCompress(reinterpret_cast<char *>(out.data()), &size,
			const_cast<char *>(reinterpret_cast<const char *>(in.data())), static_cast<unsigned>(in.size()), 9, 0,
			0) == BZ_OK);
	out.resize(size);
	return out;
}

// --- cases -----------------------------------------------------------------

void sha256Vectors()
{
	Sha256 a;
	a.update(text("abc"));
	require(a.hexFinish() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	Sha256 b;
	require(b.hexFinish() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	Sha256 c;
	const Buffer million(1000000, static_cast<std::byte>('a'));
	c.update(std::span(million).first(333333));
	c.update(std::span(million).subspan(333333));
	require(c.hexFinish() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

void jsonEscapes()
{
	const json::Object o {{"q", "a\"b\\c\n\x01"}, {"n", std::uint64_t {18446744073709551615ull}}, {"e", json::Array {}}};
	const std::string s = json::dump(o);
	require(s.find(R"("a\"b\\c\n\u0001")") != std::string::npos, s);
	require(s.find("18446744073709551615") != std::string::npos);
	require(s.find("\"e\": []") != std::string::npos);

	// Python's ensure_ascii: non-ASCII as \u escapes, a surrogate pair above
	// U+FFFF, U+FFFD for a byte that is not UTF-8.
	const std::string wide = json::dump(json::Value(std::string("\xc3\xa9\xf0\x9f\x98\x80\xff\b")));
	require(wide == "\"\\u00e9\\ud83d\\ude00\\ufffd\\b\"\n", wide);

	// The parser reads what the printer writes, keeping key order.
	const std::string text = R"({"b": [1, -2, true, null, "x\u00e9\ud83d\ude00"], "a": {"k": 18446744073709551615}})";
	const json::Value parsed = json::parse(text, "test");
	const json::Object *root = json::object(parsed);
	require(root != nullptr && root->size() == 2 && (*root)[0].first == "b");
	const json::Array *list = json::array(*json::find(*root, "b"));
	require(list != nullptr && list->size() == 5);
	require(std::get<std::int64_t>((*list)[1].v) == -2);
	require(*json::string((*list)[4]) == "x\xc3\xa9\xf0\x9f\x98\x80");
	require(json::unsignedInteger(*json::find(*json::object(*json::find(*root, "a")), "k")) == 18446744073709551615ull);
	require(json::dump(json::parse(json::dump(parsed), "again")) == json::dump(parsed));
	for (const char *bad : {"{", "[1,]", "{\"a\": 1, \"a\": 2}", "1.5", "01", "\"\\ud800\"", "[] x",
		     "18446744073709551616", "\"a\nb\""}) {
		bool refused = false;
		try {
			(void)json::parse(bad, "bad");
		} catch (const ImportError &error) {
			refused = error.kind() == ErrorKind::corrupt;
		}
		require(refused, bad);
	}
}

void lz4Blocks()
{
	// "abcd" literals, then a match of 8 at offset 4 ("abcdabcd"), then the
	// literal-only last sequence "xyz".
	Buffer block;
	put8(block, 0x44); // 4 literals, match length 4 + 4
	putText(block, "abcd");
	put16(block, 4);
	put8(block, 0x30);
	putText(block, "xyz");
	Buffer out;
	require(lz4DecodeBlock(block, out, 1 << 20) == 15);
	require(bytes::asText(out) == "abcdabcdabcdxyz");
	Buffer partial;
	require(lz4DecodeBlock(block, partial, 6) == 6);
	require(bytes::asText(partial) == "abcdab");
	Buffer bad = block;
	bad[5] = std::byte {9}; // offset 9 reaches before the output
	Buffer o2;
	require(errorOf([&] { lz4DecodeBlock(bad, o2, 1 << 20); }) == ErrorKind::corrupt);
}

void lz4Frames()
{
	// A frame of two linked blocks: a stored one, then one whose match
	// reaches into the first block's output.
	Buffer f;
	put32(f, 0x184d2204u);
	put8(f, 0x40); // version 1, linked blocks, no checksums
	put8(f, 0x40); // 64 KiB blocks
	put8(f, 0);    // header checksum (not verified)
	put32(f, 0x80000000u | 5);
	putText(f, "hello");
	Buffer b2;
	put8(b2, 0x0b); // no literals, match length 4 + 11 = 15
	put16(b2, 5);
	put8(b2, 0x10);
	putText(b2, "!");
	put32(f, b2.size());
	f.insert(f.end(), b2.begin(), b2.end());
	put32(f, 0);
	MemoryReader r(f);
	require(detectCompression(f) == Compression::lz4);
	ReaderStream raw(r);
	auto d = decompress(Compression::lz4, raw);
	require(bytes::asText(drain(*d)) == "hellohellohellohello!");
}

void streamCodecs()
{
	const Buffer data = pattern(300000, 7);
	auto check = [&](const Buffer &packed, Compression c) {
		require(detectCompression(packed) == c, std::string(compressionName(c)));
		MemoryReader r(packed);
		ReaderStream raw(r);
		auto d = decompress(c, raw);
		require(drain(*d) == data, std::string(compressionName(c)));
	};
	Buffer gz = zlibCompress(data, 31);
	check(gz, Compression::gzip);
	// Two gzip members decode as their concatenation.
	Buffer gz2 = zlibCompress(std::vector(data.begin(), data.begin() + 1000), 31);
	const Buffer tail = zlibCompress(std::vector(data.begin() + 1000, data.end()), 31);
	gz2.insert(gz2.end(), tail.begin(), tail.end());
	check(gz2, Compression::gzip);
	check(xzCompress(data), Compression::xz);
	check(bzip2Compress(data), Compression::bzip2);
	// A truncated stream is reported, not silently shortened.
	Buffer cut = xzCompress(data);
	cut.resize(cut.size() / 2);
	MemoryReader r(cut);
	ReaderStream raw(r);
	auto d = decompress(Compression::xz, raw);
	require(errorOf([&] { drain(*d); }) == ErrorKind::truncated);
}

Buffer sparseImage(const Buffer &raw, std::uint32_t blockSize)
{
	// raw chunk for block 0, a fill chunk for block 1, don't-care for the
	// rest, and a CRC chunk.
	const std::uint32_t blocks = static_cast<std::uint32_t>(raw.size() / blockSize);
	Buffer s;
	put32(s, 0xed26ff3au);
	put16(s, 1);
	put16(s, 0);
	put16(s, 28);
	put16(s, 12);
	put32(s, blockSize);
	put32(s, blocks);
	put32(s, 4);
	put32(s, 0);
	put16(s, 0xcac1);
	put16(s, 0);
	put32(s, 1);
	put32(s, 12 + blockSize);
	s.insert(s.end(), raw.begin(), raw.begin() + blockSize);
	put16(s, 0xcac2);
	put16(s, 0);
	put32(s, 1);
	put32(s, 16);
	put32(s, 0x11223344u);
	put16(s, 0xcac3);
	put16(s, 0);
	put32(s, blocks - 2);
	put32(s, 12);
	put16(s, 0xcac4);
	put16(s, 0);
	put32(s, 0);
	put32(s, 16);
	put32(s, 0);
	return s;
}

void sparseImages()
{
	Scratch dir;
	const std::uint32_t bs = 4096;
	Buffer raw = pattern(bs * 6, 3);
	for (std::size_t i = 0; i < bs; ++i)
		raw[bs + i] = static_cast<std::byte>(std::array<unsigned, 4> {0x44, 0x33, 0x22, 0x11}[i % 4]);
	std::fill(raw.begin() + 2 * bs, raw.end(), std::byte {0});
	const Buffer sparse = sparseImage(raw, bs);
	MemoryReader r(sparse, "sparse.img");
	require(isSparseImage(r));
	require(unsparse(r, dir / "raw.img", 0) == raw.size());
	require(readAll(dir / "raw.img") == raw);
	// A sparse image cut inside a chunk is truncated.
	Buffer cut = sparse;
	cut.resize(40 + bs / 2);
	MemoryReader rc(cut, "cut.img");
	require(errorOf([&] { unsparse(rc, dir / "cut.raw", 0); }) == ErrorKind::truncated);
	// A wrong major version is refused.
	Buffer v2 = sparse;
	v2[4] = std::byte {2};
	MemoryReader rv(v2, "v2.img");
	require(errorOf([&] { unsparse(rv, dir / "v2.raw", 0); }) == ErrorKind::unsupported);
}

Buffer superImage(const Buffer &system, const Buffer &vendor)
{
	// Geometry at 4096, slot 0's metadata at 12288, partition data from
	// 1 MiB: system_a (two linear extents around a zero extent), vendor_a,
	// and an empty system_b.
	Buffer img;
	padTo(img, 4096);
	put32(img, 0x616c4467u);
	put32(img, 52);
	putZeros(img, 32);
	put32(img, 65536); // metadata max size
	put32(img, 2);     // slots
	put32(img, 4096);  // logical block size
	padTo(img, 12288);
	Buffer tables;
	auto partition = [&](const char *name, std::uint32_t first, std::uint32_t count) {
		Buffer n = text(name);
		padTo(n, 36);
		tables.insert(tables.end(), n.begin(), n.end());
		put32(tables, 0);
		put32(tables, first);
		put32(tables, count);
		put32(tables, 0);
	};
	partition("system_a", 0, 3);
	partition("vendor_a", 3, 1);
	partition("system_b", 4, 0);
	const std::uint32_t extentsAt = static_cast<std::uint32_t>(tables.size());
	auto extent = [&](std::uint64_t sectors, std::uint32_t type, std::uint64_t at) {
		put64(tables, sectors);
		put32(tables, type);
		put64(tables, at);
		put32(tables, 0);
	};
	const std::uint64_t half = system.size() / 2 / 512;
	extent(half, 0, 2048);
	extent(8, 1, 0);
	extent(half, 0, 2048 + half + 64);
	extent(vendor.size() / 512, 0, 8192);
	put32(img, 0x414c5030u);
	put16(img, 10);
	put16(img, 0);
	put32(img, 128);
	putZeros(img, 32);
	put32(img, tables.size());
	putZeros(img, 32);
	put32(img, 0);
	put32(img, 3);
	put32(img, 52);
	put32(img, extentsAt);
	put32(img, 4);
	put32(img, 24);
	putZeros(img, 24); // groups and block devices tables
	padTo(img, 12288 + 128);
	img.insert(img.end(), tables.begin(), tables.end());
	padTo(img, 2048 * 512);
	img.insert(img.end(), system.begin(), system.begin() + static_cast<std::ptrdiff_t>(system.size() / 2));
	padTo(img, (2048 + half + 64) * 512);
	img.insert(img.end(), system.begin() + static_cast<std::ptrdiff_t>(system.size() / 2), system.end());
	padTo(img, 8192 * 512);
	img.insert(img.end(), vendor.begin(), vendor.end());
	return img;
}

void superImages()
{
	Scratch dir;
	const Buffer system = pattern(64 * 1024, 1), vendor = pattern(32 * 1024, 2);
	const Buffer super = superImage(system, vendor);
	MemoryReader r(super, "super.img");
	require(isSuperImage(r));
	const auto parts = readSuperPartitions(r);
	require(parts.size() == 3);
	require(parts[0].name == "system_a" && parts[0].size == system.size() + 8 * 512);
	require(parts[2].name == "system_b" && parts[2].size == 0);
	extractLogicalPartition(r, parts[0], dir / "system.img", 0);
	Buffer expect(system.begin(), system.begin() + static_cast<std::ptrdiff_t>(system.size() / 2));
	putZeros(expect, 8 * 512);
	expect.insert(expect.end(), system.begin() + static_cast<std::ptrdiff_t>(system.size() / 2), system.end());
	require(readAll(dir / "system.img") == expect);
	extractLogicalPartition(r, parts[1], dir / "vendor.img", 0);
	require(readAll(dir / "vendor.img") == vendor);
}

// Protobuf helpers for a payload manifest.
void varint(Buffer &b, std::uint64_t v)
{
	while (v >= 0x80) {
		put8(b, static_cast<unsigned>(v | 0x80));
		v >>= 7;
	}
	put8(b, static_cast<unsigned>(v));
}
void field(Buffer &b, unsigned number, std::uint64_t v)
{
	varint(b, number << 3);
	varint(b, v);
}
void field(Buffer &b, unsigned number, const Buffer &bytes)
{
	varint(b, (number << 3) | 2);
	varint(b, bytes.size());
	b.insert(b.end(), bytes.begin(), bytes.end());
}

Buffer payload(const Buffer &system, bool incremental)
{
	// system: block 0 REPLACE, block 1 REPLACE_XZ, block 2 ZERO, block 3
	// REPLACE_BZ (or SOURCE_COPY when incremental).
	const std::uint32_t bs = 4096;
	Buffer blobs;
	auto blockOf = [&](int i) { return Buffer(system.begin() + i * bs, system.begin() + (i + 1) * bs); };
	auto op = [&](unsigned type, const Buffer &data, std::uint64_t start) {
		Buffer o;
		field(o, 1, type);
		if (!data.empty()) {
			field(o, 2, blobs.size());
			field(o, 3, data.size());
			blobs.insert(blobs.end(), data.begin(), data.end());
		}
		Buffer ext;
		field(ext, 1, start);
		field(ext, 2, 1);
		field(o, 6, ext);
		return o;
	};
	Buffer part;
	field(part, 1, text("system"));
	Buffer info;
	field(info, 1, 4 * bs);
	field(part, 7, info);
	field(part, 8, op(0, blockOf(0), 0));
	field(part, 8, op(8, xzCompress(blockOf(1)), 1));
	field(part, 8, op(6, {}, 2));
	field(part, 8, incremental ? op(4, {}, 3) : op(1, bzip2Compress(blockOf(3)), 3));
	Buffer manifest;
	field(manifest, 3, bs);
	field(manifest, 13, part);
	Buffer p = text("CrAU");
	putBe64(p, 2);
	putBe64(p, manifest.size());
	putBe32(p, 0);
	p.insert(p.end(), manifest.begin(), manifest.end());
	p.insert(p.end(), blobs.begin(), blobs.end());
	return p;
}

void payloads()
{
	Scratch dir;
	Buffer system = pattern(4 * 4096, 9);
	std::fill(system.begin() + 2 * 4096, system.begin() + 3 * 4096, std::byte {0});
	const Buffer full = payload(system, false);
	MemoryReader r(full, "payload.bin");
	require(isPayload(r));
	const auto parts = readPayloadPartitions(r);
	require(parts.size() == 1 && parts[0].name == "system" && parts[0].size == system.size());
	extractPayload(
		r, [](const std::string &) { return true; }, [&](const std::string &n) { return dir / (n + ".img"); }, 0);
	require(readAll(dir / "system.img") == system);
	const Buffer inc = payload(system, true);
	MemoryReader ri(inc, "incremental.bin");
	require(errorOf([&] { readPayloadPartitions(ri); }) == ErrorKind::unsupported);
	Buffer bad = full;
	bad[3] = std::byte {'X'};
	MemoryReader rb(bad, "bad.bin");
	require(!isPayload(rb));
	require(errorOf([&] { readPayloadPartitions(rb); }) == ErrorKind::badMagic);
}

void transferLists()
{
	Scratch dir;
	const Buffer data = pattern(3 * 4096, 4);
	// Blocks 0-1 and 4 from the new data, 2-3 zeroed, an image of 5 blocks.
	const std::string list = "4\n5\n0\n0\nerase 2,0,5\nnew 4,0,2,4,5\nzero 2,2,4\n";
	MemoryReader r(data);
	ReaderStream s(r);
	require(applyTransferList(list, s, dir / "out.img", 0) == 5 * 4096);
	Buffer expect(data.begin(), data.begin() + 2 * 4096);
	putZeros(expect, 2 * 4096);
	expect.insert(expect.end(), data.begin() + 2 * 4096, data.end());
	require(readAll(dir / "out.img") == expect);
	MemoryReader r2(data);
	ReaderStream s2(r2);
	require(errorOf([&] { applyTransferList("4\n5\n0\n0\nmove 2,0,1 2,1,2\n", s2, dir / "inc.img", 0); }) ==
		ErrorKind::unsupported);
	MemoryReader r3(Buffer(4096));
	ReaderStream s3(r3);
	require(errorOf([&] { applyTransferList("4\n5\n0\n0\nnew 2,0,2\n", s3, dir / "short.img", 0); }) ==
		ErrorKind::truncated);
}

struct ZipFile {
	std::string name;
	Buffer data;
	bool deflate;
};

Buffer zipArchive(const std::vector<ZipFile> &files)
{
	Buffer z, central;
	for (const ZipFile &f : files) {
		const Buffer body = f.deflate ? zlibCompress(f.data, -15) : f.data;
		const std::uint32_t crc =
			static_cast<std::uint32_t>(crc32(0, reinterpret_cast<const Bytef *>(f.data.data()), static_cast<uInt>(f.data.size())));
		const std::uint32_t offset = static_cast<std::uint32_t>(z.size());
		put32(z, 0x04034b50u);
		put16(z, 20);
		put16(z, 0);
		put16(z, f.deflate ? 8 : 0);
		put32(z, 0);
		put32(z, crc);
		put32(z, body.size());
		put32(z, f.data.size());
		put16(z, f.name.size());
		put16(z, 0);
		putText(z, f.name);
		z.insert(z.end(), body.begin(), body.end());
		put32(central, 0x02014b50u);
		put16(central, 20);
		put16(central, 20);
		put16(central, 0);
		put16(central, f.deflate ? 8 : 0);
		put32(central, 0);
		put32(central, crc);
		put32(central, body.size());
		put32(central, f.data.size());
		put16(central, f.name.size());
		put16(central, 0);
		put16(central, 0);
		put16(central, 0);
		put16(central, 0);
		put32(central, 0);
		put32(central, offset);
		putText(central, f.name);
	}
	const std::uint32_t dirOffset = static_cast<std::uint32_t>(z.size());
	z.insert(z.end(), central.begin(), central.end());
	put32(z, 0x06054b50u);
	put16(z, 0);
	put16(z, 0);
	put16(z, files.size());
	put16(z, files.size());
	put32(z, central.size());
	put32(z, dirOffset);
	put16(z, 0);
	return z;
}

void zips()
{
	const Buffer a = pattern(70000, 5), b = text("short text");
	const Buffer z = zipArchive({{"dir/a.bin", a, true}, {"b.txt", b, false}});
	MemoryReader r(z, "test.zip");
	require(isZip(r));
	const auto entries = readZipDirectory(r);
	require(entries.size() == 2 && entries[0].name == "dir/a.bin" && entries[0].method == 8);
	auto sa = openZipEntry(r, entries[0]);
	require(drain(*sa) == a);
	auto sb = openZipEntry(r, entries[1]);
	require(drain(*sb) == b);
	Buffer cut = z;
	cut.resize(cut.size() - 30);
	MemoryReader rc(cut, "cut.zip");
	require(errorOf([&] { readZipDirectory(rc); }) == ErrorKind::badMagic);
}

Buffer tarEntry(const std::string &name, const Buffer &data)
{
	Buffer h;
	Buffer n = text(name);
	padTo(n, 100);
	h.insert(h.end(), n.begin(), n.end());
	putText(h, "0000644");
	put8(h, 0);
	putText(h, "0000000");
	put8(h, 0);
	putText(h, "0000000");
	put8(h, 0);
	char size[32];
	std::snprintf(size, sizeof size, "%011llo", static_cast<unsigned long long>(data.size()));
	putText(h, std::string_view(size).substr(0, 11));
	put8(h, 0);
	putText(h, "00000000000");
	put8(h, 0);
	putText(h, "        ");
	putText(h, "0");
	padTo(h, 257);
	putText(h, "ustar");
	put8(h, 0);
	putText(h, "00");
	padTo(h, 512);
	unsigned sum = 0;
	for (const std::byte x : h)
		sum += static_cast<unsigned>(x);
	char chk[16];
	std::snprintf(chk, sizeof chk, "%06o", sum);
	std::memcpy(h.data() + 148, chk, 7);
	h.insert(h.end(), data.begin(), data.end());
	padTo(h, 512 + (data.size() + 511) / 512 * 512);
	return h;
}

void tars()
{
	const Buffer a = pattern(1500, 6), b = text("vendor");
	Buffer t = tarEntry("system.img", a);
	const Buffer e2 = tarEntry("vendor.img", b);
	t.insert(t.end(), e2.begin(), e2.end());
	putZeros(t, 1024);
	putText(t, "0123456789abcdef0123456789abcdef  AP_TEST.tar\n"); // Odin's md5 line
	require(isTar(t));
	MemoryReader r(t);
	ReaderStream s(r);
	std::map<std::string, Buffer> seen;
	walkTar(s, [&](const TarEntry &e, Stream &body) { seen[e.name] = drain(body); });
	require(seen.size() == 2 && seen["system.img"] == a && seen["vendor.img"] == b);
}

Buffer cpioArchive(const std::vector<std::pair<std::string, std::string>> &files)
{
	Buffer c;
	auto entry = [&](const std::string &name, const std::string &data, unsigned mode) {
		char h[160];
		std::snprintf(h, sizeof h, "070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X", 1u, mode, 0u, 0u,
			1u, 0u, static_cast<unsigned>(data.size()), 0u, 0u, 0u, 0u, static_cast<unsigned>(name.size() + 1), 0u);
		putText(c, std::string_view(h, 110));
		putText(c, name);
		put8(c, 0);
		while (c.size() % 4)
			put8(c, 0);
		putText(c, data);
		while (c.size() % 4)
			put8(c, 0);
	};
	for (const auto &[n, d] : files)
		entry(n, d, 0100644);
	entry("TRAILER!!!", "", 0);
	return c;
}

void bootImages()
{
	const Buffer cpio = cpioArchive({{"init.rc", "service ueventd /system/bin/ueventd\n    class core\n"},
		{"etc/other.rc", "service hidden /x\n"}});
	const Buffer gz = zlibCompress(cpio, 31);
	// Header version 0, 2 KiB pages, a 3000-byte kernel.
	Buffer v0 = text("ANDROID!");
	put32(v0, 3000);
	put32(v0, 0);
	put32(v0, gz.size());
	padTo(v0, 36);
	put32(v0, 2048);
	put32(v0, 0);
	padTo(v0, 2048 + 4096);
	v0.insert(v0.end(), gz.begin(), gz.end());
	padTo(v0, 8192 + 2048);
	MemoryReader r0(v0, "boot.img");
	require(isBootImage(r0));
	require(bootImageRamdisk(r0) == gz);
	// Header version 4 (init_boot): no kernel, 4 KiB pages.
	Buffer v4 = text("ANDROID!");
	put32(v4, 0);
	put32(v4, cpio.size());
	padTo(v4, 40);
	put32(v4, 4);
	padTo(v4, 4096);
	v4.insert(v4.end(), cpio.begin(), cpio.end());
	padTo(v4, 8192);
	MemoryReader r4(v4, "init_boot.img");
	require(bootImageRamdisk(r4) == cpio);
	const auto files = readCpio(cpio, [](const std::string &n) { return n.size() > 3 && n.substr(n.size() - 3) == ".rc"; });
	require(files.size() == 2 && files[0].first == "init.rc");
}

void buildProps()
{
	Properties p;
	parseBuildProp("# comment\nro.build.version.sdk=34\n import /x.prop\nro.product.model = Pixel 9 \n=bad\nro.x=1\nro.x=2", p);
	require(p.at("ro.build.version.sdk") == "34");
	require(p.at("ro.product.model") == "Pixel 9");
	require(p.at("ro.x") == "2");
	require(p.count("") == 0);
}

void initRcFiles()
{
	InitRc rc;
	parseInitRc("import /init.${ro.hardware}.rc\n"
		    "on early-init && property:a=b\n    write /proc/x 1\n"
		    "service zygote /system/bin/app_process64 -Xzygote /system/bin --zygote \\\n"
		    "        --start-system-server\n"
		    "    class main\n    user root\n    # a comment\n"
		    "service once \"/system/bin/do it\" arg\n    oneshot\n    disabled\n    class core late_start\n",
		"system:/init.rc", rc);
	parseInitRc("service zygote /other\n", "vendor:/etc/init/x.rc", rc);
	require(rc.imports.size() == 1);
	require(rc.triggers.size() == 1 && rc.triggers[0] == "early-init && property:a=b");
	require(rc.services.size() == 2);
	const InitService &z = rc.services[0];
	require(z.name == "zygote" && z.argv.size() == 5 && z.argv.back() == "--start-system-server");
	require(z.classes.size() == 1 && z.classes[0] == "main" && z.user == "root" && z.source == "system:/init.rc");
	const InitService &o = rc.services[1];
	require(o.argv[0] == "/system/bin/do it" && o.oneshot && o.disabled && o.classes.size() == 2);
}

void pathSuggestions()
{
	Properties sys17 {{"ro.build.version.sdk", "37"}, {"ro.build.version.release", "17"},
		{"ro.product.cpu.abilist", "arm64-v8a,armeabi-v7a,armeabi"}};
	Properties trebleVendor {{"ro.treble.enabled", "true"}};
	require(summarize(sys17, trebleVendor, true).suggestedPath == "T");
	Properties sys14 = sys17;
	sys14["ro.build.version.sdk"] = "34";
	require(summarize(sys14, trebleVendor, true).suggestedPath == "L");
	Properties kk {{"ro.build.version.sdk", "19"}, {"ro.product.cpu.abi", "armeabi-v7a"}, {"ro.product.cpu.abi2", "armeabi"}};
	const Summary s = summarize(kk, {}, false);
	require(s.suggestedPath == "L" && s.abis.size() == 2 && !s.treble);
	Properties x86 {{"ro.build.version.sdk", "30"}, {"ro.product.cpu.abilist", "x86_64,x86"}};
	require(summarize(x86, trebleVendor, true).suggestedPath == "unsupported");
	Properties arm32 {{"ro.build.version.sdk", "37"}, {"ro.product.cpu.abilist", "armeabi-v7a,armeabi"}};
	require(summarize(arm32, trebleVendor, true).suggestedPath == "L");
	require(summarize({}, {}, false).suggestedPath == "unknown");
}

void noSpace()
{
	Scratch dir;
	FileWriter w(dir / "big.img", ~std::uint64_t {0} >> 1);
	require(errorOf([&] { w.write(pattern(16, 1)); }) == ErrorKind::noSpace);
}

void importZipOfImages()
{
	// A ZIP holding a sparse "system" image (no file system: the importer
	// still places it), a vendor image and a radio image it skips.
	Scratch dir;
	const Buffer raw = pattern(4096 * 4, 11);
	Buffer system = raw;
	for (std::size_t i = 0; i < 4096; ++i)
		system[4096 + i] = static_cast<std::byte>(std::array<unsigned, 4> {0x44, 0x33, 0x22, 0x11}[i % 4]);
	std::fill(system.begin() + 2 * 4096, system.end(), std::byte {0});
	const Buffer zip = zipArchive({{"IMAGES/system_a.img", sparseImage(system, 4096), true},
		{"vendor.img", pattern(8192, 2), false}, {"radio.img", pattern(100, 3), false}});
	dir.write("update.zip", zip);
	std::vector<std::string> log;
	ImportOptions options;
	options.reserveBytes = 0;
	options.log = [&](std::string_view l) { log.emplace_back(l); };
	const fsys::path manifest = importFirmware(dir / "update.zip", dir / "bundle", options);
	require(readAll(dir / "bundle/partitions/system.img") == system);
	require(readAll(dir / "bundle/partitions/vendor.img") == pattern(8192, 2));
	require(!fsys::exists(dir / "bundle/partitions/radio.img"));
	require(!fsys::exists(dir / "bundle/.work"), "the scratch directory is removed");
	const std::string m(bytes::asText(readAll(manifest)));
	require(m.find("\"skipped_partitions\": [\n    \"radio\"") != std::string::npos, m);
	require(m.find("\"formats\": [\n      \"zip\",\n      \"sparse\"") != std::string::npos, m);
	require(m.find("\"suggested\": \"unknown\"") != std::string::npos, m);
	// The same bundle path cannot be imported into twice.
	require(errorOf([&] { importFirmware(dir / "update.zip", dir / "bundle", options); }) == ErrorKind::io);
}

void importWithoutSystem()
{
	Scratch dir;
	dir.write("vendor_only.zip", zipArchive({{"vendor.img", pattern(4096, 1), false}}));
	ImportOptions options;
	options.reserveBytes = 0;
	require(errorOf([&] { importFirmware(dir / "vendor_only.zip", dir / "bundle", options); }) ==
		ErrorKind::notFound);
	require(!fsys::exists(dir / "bundle"), "a failed import leaves no bundle");
	dir.write("garbage.bin", pattern(10000, 5));
	require(errorOf([&] { importFirmware(dir / "garbage.bin", dir / "bundle2", options); }) == ErrorKind::notFound);
}

void cApi()
{
	Scratch dir;
	dir.write("vendor_only.zip", zipArchive({{"vendor.img", pattern(4096, 1), false}}));
	char error[256], manifest[256];
	const std::string firmware = (dir / "vendor_only.zip").string();
	const std::string bundle = (dir / "bundle").string();
	require(firmarium_import(firmware.c_str(), bundle.c_str(), nullptr, 0, nullptr, nullptr, manifest, sizeof manifest,
			error, sizeof error) == FIRMARIUM_IMPORT_NOT_FOUND);
	require(std::string(error).rfind("not-found: ", 0) == 0, error);
	// A log callback that asks to stop cancels the import.
	const Buffer zip = zipArchive({{"system.img", pattern(4096, 3), false}});
	dir.write("system.zip", zip);
	const std::string firmware2 = (dir / "system.zip").string();
	int lines = 0;
	auto stop = [](void *context, const char *) -> int { return ++*static_cast<int *>(context) >= 1; };
	require(firmarium_import(firmware2.c_str(), bundle.c_str(), nullptr, 0, stop, &lines, manifest, sizeof manifest,
			error, sizeof error) == FIRMARIUM_IMPORT_CANCELLED);
	require(!fsys::exists(dir / "bundle"), "a cancelled import leaves no bundle");
	// A tiny error buffer still gets a terminated prefix.
	char tiny[4];
	require(firmarium_import(firmware.c_str(), bundle.c_str(), nullptr, 0, nullptr, nullptr, nullptr, 0, tiny,
			sizeof tiny) == FIRMARIUM_IMPORT_NOT_FOUND);
	require(std::string(tiny) == "not");
	require(firmarium_import(firmware2.c_str(), bundle.c_str(), nullptr, 0, nullptr, nullptr, manifest, sizeof manifest,
			error, sizeof error) == FIRMARIUM_IMPORT_OK);
	require(fsys::exists(manifest), manifest);
}

const std::map<std::string, std::function<void()>> cases = {
	{"sha256", sha256Vectors},
	{"json", jsonEscapes},
	{"lz4-blocks", lz4Blocks},
	{"lz4-frames", lz4Frames},
	{"stream-codecs", streamCodecs},
	{"sparse", sparseImages},
	{"super", superImages},
	{"payload", payloads},
	{"transfer-list", transferLists},
	{"zip", zips},
	{"tar", tars},
	{"boot-image", bootImages},
	{"build-prop", buildProps},
	{"init-rc", initRcFiles},
	{"path-suggestion", pathSuggestions},
	{"no-space", noSpace},
	{"import-zip", importZipOfImages},
	{"import-without-system", importWithoutSystem},
	{"c-api", cApi},
};

} // namespace

int main(int argc, char **argv)
{
	if (argc == 2 && std::string_view(argv[1]) == "--list") {
		for (const auto &[name, run] : cases)
			std::printf("%s\n", name.c_str());
		return 0;
	}
	if (argc != 2 || !cases.count(argv[1])) {
		std::fprintf(stderr, "usage: firmarium-importer-tests CASE | --list\n");
		return 2;
	}
	cases.at(argv[1])();
	return 0;
}
