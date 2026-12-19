// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Path T assembler: firmarium/tools/path-t-release.py and the part of
// android/lineage-24/tools/ubd-disk.py `assemble` it uses, for a host with
// no Python (the iOS application). The disk geometry, partition GUIDs and
// data disk template are the base layout's own, which ubd-disk.py made from
// the release's disk policy, so the two produce the same bytes
// (tests/test_path_t.py compares them).
#include "firmarium/path_t.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <system_error>
#include <vector>

#include "io.hpp"
#include "json.hpp"
#include "sha256.hpp"

namespace firmarium {

namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 7> basePartitions{
	"init_boot", "recovery", "system", "system_ext", "product", "vendor", "odm"};
constexpr std::array<std::string_view, 3> fromBundle{"system", "system_ext", "product"};
constexpr std::array<std::string_view, 2> bootPartitions{"init_boot", "recovery"};
constexpr std::string_view fstabPath = "first_stage_ramdisk/system/etc/fstab.uml";
constexpr std::uint32_t erofsMagic = 0xE0F5E1E2u;
constexpr std::uint64_t sectorSize = 512;
constexpr std::uint64_t entrySize = 128;
constexpr std::size_t copyChunk = 1u << 20;

void log(const PathTOptions &options, const std::string &line)
{
	if (options.log)
		options.log(line);
}

std::string readText(const fs::path &path, const std::string &label)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
		fail(ErrorKind::io, "cannot read " + label + " " + path.filename().string());
	std::ostringstream text;
	text << in.rdbuf();
	if (in.bad())
		fail(ErrorKind::io, "cannot read " + label + " " + path.filename().string());
	return std::move(text).str();
}

json::Value readObject(const fs::path &path, const std::string &label)
{
	if (!fs::is_regular_file(path))
		fail(ErrorKind::notFound, label + " " + path.filename().string() + " is missing");
	json::Value value = json::parse(readText(path, label), label);
	if (json::object(value) == nullptr)
		fail(ErrorKind::corrupt, label + " is not an object");
	return value;
}

const json::Object &member(const json::Object &owner, std::string_view key, const std::string &label)
{
	const json::Value *value = json::find(owner, key);
	const json::Object *object = value != nullptr ? json::object(*value) : nullptr;
	if (object == nullptr)
		fail(ErrorKind::corrupt, label + " has no object " + std::string(key));
	return *object;
}

std::uint64_t integer(const json::Object &owner, std::string_view key, const std::string &label)
{
	const json::Value *value = json::find(owner, key);
	const auto number = value != nullptr ? json::unsignedInteger(*value) : std::nullopt;
	if (!number)
		fail(ErrorKind::corrupt, label + " has no unsigned integer " + std::string(key));
	return *number;
}

std::string text(const json::Object &owner, std::string_view key, const std::string &label)
{
	const json::Value *value = json::find(owner, key);
	const std::string *string = value != nullptr ? json::string(*value) : nullptr;
	if (string == nullptr)
		fail(ErrorKind::corrupt, label + " has no string " + std::string(key));
	return *string;
}

// The value of KEY, or null; what Python's dict.get gives.
json::Value get(const json::Object &owner, std::string_view key)
{
	const json::Value *value = json::find(owner, key);
	return value != nullptr ? *value : json::Value{};
}

// Python truthiness of a JSON value.
bool truthy(const json::Value &value)
{
	return std::visit(
		[](const auto &v) -> bool {
			using T = std::decay_t<decltype(v)>;
			if constexpr (std::is_same_v<T, std::nullptr_t>)
				return false;
			else if constexpr (std::is_same_v<T, bool>)
				return v;
			else if constexpr (std::is_same_v<T, std::int64_t> || std::is_same_v<T, std::uint64_t>)
				return v != 0;
			else
				return !v.empty();
		},
		value.v);
}

std::uint64_t alignUp(std::uint64_t value, std::uint64_t alignment)
{
	return (value + alignment - 1) / alignment * alignment;
}

void put16(std::byte *at, std::uint16_t v)
{
	for (int n = 0; n < 2; ++n)
		at[n] = static_cast<std::byte>(v >> (8 * n));
}

void put32(std::byte *at, std::uint32_t v)
{
	for (int n = 0; n < 4; ++n)
		at[n] = static_cast<std::byte>(v >> (8 * n));
}

void put64(std::byte *at, std::uint64_t v)
{
	for (int n = 0; n < 8; ++n)
		at[n] = static_cast<std::byte>(v >> (8 * n));
}

std::uint32_t get32(const std::vector<std::byte> &data, std::size_t at)
{
	std::uint32_t v = 0;
	for (int n = 3; n >= 0; --n)
		v = (v << 8) | std::to_integer<std::uint32_t>(data[at + static_cast<std::size_t>(n)]);
	return v;
}

// A GUID's 16 bytes in the GPT's mixed-endian order (Python's uuid bytes_le).
std::array<std::byte, 16> guidBytes(const std::string &guid, const std::string &label)
{
	std::string hex;
	for (char c : guid)
		if (c != '-' && c != '{' && c != '}')
			hex.push_back(c);
	if (hex.size() > 9 && (hex.starts_with("urn:uuid:") || hex.starts_with("URN:UUID:")))
		hex.erase(0, 9);
	if (hex.size() != 32)
		fail(ErrorKind::corrupt, label + " is not a GUID: " + guid);
	std::array<std::uint8_t, 16> raw{};
	for (std::size_t n = 0; n < 16; ++n) {
		const auto nibble = [&](char c) -> int {
			if (c >= '0' && c <= '9')
				return c - '0';
			if (c >= 'a' && c <= 'f')
				return c - 'a' + 10;
			if (c >= 'A' && c <= 'F')
				return c - 'A' + 10;
			fail(ErrorKind::corrupt, label + " is not a GUID: " + guid);
		};
		raw[n] = static_cast<std::uint8_t>(nibble(hex[2 * n]) << 4 | nibble(hex[2 * n + 1]));
	}
	static constexpr std::array<std::size_t, 16> order{3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	std::array<std::byte, 16> out{};
	for (std::size_t n = 0; n < 16; ++n)
		out[n] = static_cast<std::byte>(raw[order[n]]);
	return out;
}

std::uint32_t crc32Of(std::span<const std::byte> data)
{
	uLong crc = ::crc32(0L, Z_NULL, 0);
	std::size_t done = 0;
	while (done < data.size()) {
		const auto piece = static_cast<uInt>(std::min<std::size_t>(data.size() - done, 1u << 30));
		crc = ::crc32(crc, reinterpret_cast<const Bytef *>(data.data() + done), piece);
		done += piece;
	}
	return static_cast<std::uint32_t>(crc);
}

// --- images -------------------------------------------------------------------

std::vector<std::byte> emptyErofs()
{
	std::vector<std::byte> block(4096);
	constexpr std::uint16_t rootNid = 64; // 64 * 32 = byte 2048
	std::byte *sb = block.data() + 1024;
	put32(sb + 0, erofsMagic);
	sb[12] = std::byte{12}; // blkszbits
	put16(sb + 14, rootNid);
	put64(sb + 16, 1); // inos
	put32(sb + 36, 1); // blocks
	std::memcpy(sb + 64, "firmarium-empty", 15);
	// Compact inode, FLAT_INLINE, with "." and ".." inline.
	std::byte *inode = block.data() + 2048;
	constexpr std::uint32_t direntBytes = 12 + 12 + 3;
	put16(inode + 0, 2 << 1);
	put16(inode + 4, 040755);
	put16(inode + 6, 2);
	put32(inode + 8, direntBytes);
	put32(inode + 20, 1);
	std::byte *dirents = block.data() + 2080;
	put64(dirents + 0, rootNid);
	put16(dirents + 8, 24);
	dirents[10] = std::byte{2};
	put64(dirents + 12, rootNid);
	put16(dirents + 20, 25);
	dirents[22] = std::byte{2};
	std::memcpy(dirents + 24, "...", 3);
	return block;
}

std::string filesystemOf(const Reader &image)
{
	if (image.size() < 1024 + 64)
		return "none";
	const auto head = image.read(1024, 64);
	if (get32(head, 0) == erofsMagic)
		return "erofs";
	if ((std::to_integer<unsigned>(head[56]) | std::to_integer<unsigned>(head[57]) << 8) == 0xEF53)
		return "ext4";
	return "none";
}

std::vector<std::string_view> splitLines(std::string_view textValue)
{
	std::vector<std::string_view> lines;
	std::size_t start = 0;
	for (std::size_t at = 0; at < textValue.size();) {
		const char c = textValue[at];
		if (c == '\n' || c == '\r' || c == '\v' || c == '\f' || c == '\x1c' || c == '\x1d' ||
		    c == '\x1e') {
			lines.push_back(textValue.substr(start, at - start));
			at += (c == '\r' && at + 1 < textValue.size() && textValue[at + 1] == '\n') ? 2 : 1;
			start = at;
		} else {
			++at;
		}
	}
	if (start < textValue.size())
		lines.push_back(textValue.substr(start));
	return lines;
}

std::vector<std::string> fields(std::string_view line)
{
	std::vector<std::string> out;
	std::size_t at = 0;
	const auto blank = [](char c) {
		return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f' ||
		       c == '\x1c' || c == '\x1d' || c == '\x1e' || c == '\x1f';
	};
	while (at < line.size()) {
		while (at < line.size() && blank(line[at]))
			++at;
		const std::size_t start = at;
		while (at < line.size() && !blank(line[at]))
			++at;
		if (at > start)
			out.emplace_back(line.substr(start, at - start));
	}
	return out;
}

// An ext4 entry after the EROFS one of each of PARTITIONS, and no entry of
// DROPPED.
std::string patchFstab(std::string_view fstab, const std::vector<std::string> &partitions,
	const std::vector<std::string> &dropped)
{
	std::vector<std::string> out;
	for (const auto line : splitLines(fstab)) {
		const auto f = fields(line);
		if (f.size() >= 2 && std::any_of(dropped.begin(), dropped.end(), [&](const std::string &name) {
			    return f[0] == "/dev/block/by-name/" + name && f[1] == "/" + name;
		    }))
			continue;
		out.emplace_back(line);
		for (const auto &name : partitions) {
			if (f.size() >= 3 && f[0] == "/dev/block/by-name/" + name && f[2] == "erofs") {
				std::string entry = f[0] + " " + f[1] + " ext4 ro";
				for (std::size_t n = 4; n < f.size(); ++n)
					entry += " " + f[n];
				out.push_back(std::move(entry));
			}
		}
	}
	std::vector<std::string> missing;
	for (const auto &name : partitions) {
		const bool present = std::any_of(out.begin(), out.end(), [&](const std::string &line) {
			const auto f = fields(line);
			return f.size() >= 3 && f[0] == "/dev/block/by-name/" + name && f[1] == "/" + name &&
			       f[2] == "ext4";
		});
		if (!present)
			missing.push_back(name);
	}
	if (!missing.empty()) {
		std::string names;
		for (const auto &name : missing)
			names += (names.empty() ? "" : ", ") + name;
		fail(ErrorKind::unsupported, "the base fstab has no EROFS entry for " + names);
	}
	std::string result;
	for (std::size_t n = 0; n < out.size(); ++n)
		result += out[n] + (n + 1 < out.size() ? "\n" : "");
	return result + "\n";
}

std::uint32_t cpioField(const std::vector<std::byte> &archive, std::size_t at)
{
	std::uint32_t v = 0;
	for (std::size_t n = 0; n < 8; ++n) {
		const auto c = std::to_integer<char>(archive[at + n]);
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= static_cast<std::uint32_t>(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= static_cast<std::uint32_t>(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= static_cast<std::uint32_t>(c - 'A' + 10);
		else
			fail(ErrorKind::corrupt, "init_boot's ramdisk has a malformed cpio header");
	}
	return v;
}

std::vector<std::byte> cpioReplaceFstab(const std::vector<std::byte> &archive,
	const std::vector<std::string> &partitions, const std::vector<std::string> &dropped)
{
	std::vector<std::byte> out;
	out.reserve(archive.size() + 4096);
	std::size_t at = 0;
	bool found = false;
	const auto pad = [&] {
		while (out.size() % 4)
			out.push_back(std::byte{0});
	};
	while (at + 110 <= archive.size()) {
		const auto magic = std::string_view(reinterpret_cast<const char *>(archive.data() + at), 6);
		if (magic != "070701" && magic != "070702") {
			if (archive[at] == std::byte{0}) {
				out.push_back(std::byte{0});
				++at;
				continue;
			}
			fail(ErrorKind::unsupported, "init_boot's ramdisk is not a newc cpio archive");
		}
		const std::uint32_t size = cpioField(archive, at + 54);
		const std::uint32_t nameSize = cpioField(archive, at + 94);
		if (nameSize == 0 || at + 110 + nameSize > archive.size())
			fail(ErrorKind::truncated, "init_boot's ramdisk ends inside a cpio header");
		const std::string name(reinterpret_cast<const char *>(archive.data() + at + 110), nameSize - 1);
		const std::size_t dataAt = (at + 110 + nameSize + 3) & ~std::size_t{3};
		if (dataAt + size > archive.size())
			fail(ErrorKind::truncated, "init_boot's ramdisk ends inside " + name);
		std::vector<std::byte> header(archive.begin() + static_cast<std::ptrdiff_t>(at),
			archive.begin() + static_cast<std::ptrdiff_t>(at + 110));
		std::vector<std::byte> data(archive.begin() + static_cast<std::ptrdiff_t>(dataAt),
			archive.begin() + static_cast<std::ptrdiff_t>(dataAt + size));
		if (name == fstabPath) {
			const std::string patched = patchFstab(
				std::string_view(reinterpret_cast<const char *>(data.data()), data.size()), partitions, dropped);
			data.assign(reinterpret_cast<const std::byte *>(patched.data()),
				reinterpret_cast<const std::byte *>(patched.data() + patched.size()));
			char hex[9];
			std::snprintf(hex, sizeof hex, "%08X", static_cast<unsigned>(data.size()));
			std::memcpy(header.data() + 54, hex, 8);
			found = true;
		}
		out.insert(out.end(), header.begin(), header.end());
		out.insert(out.end(), archive.begin() + static_cast<std::ptrdiff_t>(at + 110),
			archive.begin() + static_cast<std::ptrdiff_t>(dataAt));
		out.insert(out.end(), data.begin(), data.end());
		pad();
		at = (dataAt + size + 3) & ~std::size_t{3};
	}
	if (at < archive.size())
		out.insert(out.end(), archive.begin() + static_cast<std::ptrdiff_t>(at), archive.end());
	if (!found)
		fail(ErrorKind::unsupported, "init_boot's ramdisk has no " + std::string(fstabPath));
	return out;
}

// A kernel-less boot image (header version 4) whose ramdisk's first-stage
// fstab also mounts PARTITIONS as ext4 and no longer mounts DROPPED, without
// its boot signature.
std::vector<std::byte> patchInitBoot(const Reader &source, const std::vector<std::string> &partitions,
	const std::vector<std::string> &dropped)
{
	if (source.size() < 4096)
		fail(ErrorKind::corrupt, "the base init_boot is not a boot image of header version 4");
	const auto header = source.read(0, 4096);
	if (std::memcmp(header.data(), "ANDROID!", 8) != 0 || get32(header, 40) != 4)
		fail(ErrorKind::unsupported, "the base init_boot is not a boot image of header version 4");
	if (get32(header, 8) != 0)
		fail(ErrorKind::unsupported, "the base init_boot carries a kernel");
	const std::uint32_t ramdiskSize = get32(header, 12);
	if (4096ull + ramdiskSize > source.size())
		fail(ErrorKind::truncated, "the base init_boot ends inside its ramdisk");
	const auto ramdisk = source.read(4096, ramdiskSize);
	if (ramdisk.size() < 6 || (std::memcmp(ramdisk.data(), "070701", 6) != 0 &&
					  std::memcmp(ramdisk.data(), "070702", 6) != 0))
		fail(ErrorKind::unsupported, "init_boot's ramdisk is compressed; only an uncompressed one is patched");
	const auto patched = cpioReplaceFstab(ramdisk, partitions, dropped);
	std::vector<std::byte> out(header);
	put32(out.data() + 12, static_cast<std::uint32_t>(patched.size()));
	put32(out.data() + 1580, 0); // boot_signature_size
	out.insert(out.end(), patched.begin(), patched.end());
	out.resize(alignUp(out.size(), 4096));
	return out;
}

// --- the system disk ----------------------------------------------------------

struct Entry {
	std::string name;
	std::string typeGuid;
	std::string uniqueGuid;
	const Reader *source = nullptr;
	std::uint64_t imageBytes = 0;
	std::uint64_t start = 0;
	std::uint64_t length = 0;
	std::string sha256;
};

std::vector<std::byte> partitionTable(const std::vector<Entry> &placed, std::uint64_t entryCount)
{
	std::vector<std::byte> table(static_cast<std::size_t>(entryCount * entrySize));
	for (std::size_t index = 0; index < placed.size(); ++index) {
		const Entry &entry = placed[index];
		std::byte *at = table.data() + index * entrySize;
		const auto type = guidBytes(entry.typeGuid, "partition " + entry.name + " type");
		const auto unique = guidBytes(entry.uniqueGuid, "partition " + entry.name + " unique GUID");
		std::memcpy(at, type.data(), 16);
		std::memcpy(at + 16, unique.data(), 16);
		put64(at + 32, entry.start / sectorSize);
		put64(at + 40, (entry.start + entry.length) / sectorSize - 1);
		if (entry.name.size() > 36)
			fail(ErrorKind::unsupported, "partition name is too long for GPT: " + entry.name);
		for (std::size_t n = 0; n < entry.name.size(); ++n)
			put16(at + 56 + 2 * n, static_cast<std::uint8_t>(entry.name[n]));
	}
	return table;
}

std::vector<std::byte> gptHeader(std::uint64_t sectorCount, std::uint64_t tableSectors,
	std::uint64_t entryCount, const std::array<std::byte, 16> &diskGuid, std::uint64_t current,
	std::uint64_t backup, std::uint64_t entries, std::uint32_t entriesCrc)
{
	std::vector<std::byte> header(sectorSize);
	std::byte *h = header.data();
	std::memcpy(h, "EFI PART", 8);
	put32(h + 8, 0x00010000);
	put32(h + 12, 92);
	put64(h + 24, current);
	put64(h + 32, backup);
	put64(h + 40, 2 + tableSectors);
	put64(h + 48, sectorCount - tableSectors - 2);
	std::memcpy(h + 56, diskGuid.data(), 16);
	put64(h + 72, entries);
	put32(h + 80, static_cast<std::uint32_t>(entryCount));
	put32(h + 84, static_cast<std::uint32_t>(entrySize));
	put32(h + 88, entriesCrc);
	put32(h + 16, crc32Of(std::span(header).first(92)));
	return header;
}

std::vector<std::byte> protectiveMbr(std::uint64_t sectorCount)
{
	std::vector<std::byte> mbr(sectorSize);
	std::byte *p = mbr.data() + 446;
	p[1] = std::byte{0};
	p[2] = std::byte{2};
	p[3] = std::byte{0};
	p[4] = std::byte{0xEE};
	p[5] = p[6] = p[7] = std::byte{0xff};
	put32(p + 8, 1);
	put32(p + 12, static_cast<std::uint32_t>(std::min<std::uint64_t>(sectorCount - 1, 0xFFFFFFFFull)));
	mbr[510] = std::byte{0x55};
	mbr[511] = std::byte{0xaa};
	return mbr;
}

// Writes the disk front to back, hashing every byte: the whole disk and,
// while a partition's range is open, that partition.
class DiskWriter {
public:
	DiskWriter(const fs::path &path, std::uint64_t reserve) : out_(path, reserve) {}

	void data(std::span<const std::byte> bytes)
	{
		out_.write(bytes);
		hash(bytes);
	}

	void zeros(std::uint64_t count)
	{
		static const std::vector<std::byte> zero(copyChunk);
		out_.zeroAt(out_.position(), count);
		while (count) {
			const auto piece = static_cast<std::size_t>(std::min<std::uint64_t>(count, zero.size()));
			hash(std::span(zero).first(piece));
			count -= piece;
		}
	}

	void zerosTo(std::uint64_t offset)
	{
		if (offset < out_.position())
			fail(ErrorKind::corrupt, "the system disk's regions overlap");
		zeros(offset - out_.position());
	}

	void openPartition() { partition_.emplace(); }
	std::string closePartition()
	{
		std::string digest = partition_->hexFinish();
		partition_.reset();
		return digest;
	}

	std::uint64_t position() const { return out_.position(); }

	std::string finish(std::uint64_t size)
	{
		out_.finish(size);
		return disk_.hexFinish();
	}

private:
	void hash(std::span<const std::byte> bytes)
	{
		disk_.update(bytes);
		if (partition_)
			partition_->update(bytes);
	}

	FileWriter out_;
	Sha256 disk_;
	std::optional<Sha256> partition_;
};

struct Assembled {
	std::uint64_t size = 0;
	std::string sha256;
	std::vector<Entry> placed;
};

// ubd-disk.py assemble: the boot containers first, then the file systems
// largest first, each exactly its image rounded up to the alignment.
Assembled assembleDisk(std::vector<Entry> entries, std::uint64_t alignment, std::uint64_t entryCount,
	const std::string &diskGuid, const fs::path &diskPath, const PathTOptions &options)
{
	std::stable_partition(entries.begin(), entries.end(), [](const Entry &e) {
		return std::find(bootPartitions.begin(), bootPartitions.end(), e.name) != bootPartitions.end();
	});
	const auto bootEnd = std::find_if(entries.begin(), entries.end(), [](const Entry &e) {
		return std::find(bootPartitions.begin(), bootPartitions.end(), e.name) == bootPartitions.end();
	});
	std::sort(entries.begin(), bootEnd, [](const Entry &a, const Entry &b) {
		return std::find(bootPartitions.begin(), bootPartitions.end(), a.name) <
		       std::find(bootPartitions.begin(), bootPartitions.end(), b.name);
	});
	std::sort(bootEnd, entries.end(), [](const Entry &a, const Entry &b) {
		return a.imageBytes != b.imageBytes ? a.imageBytes > b.imageBytes : a.name < b.name;
	});
	if (entryCount < 1 || entryCount > 4096 || entryCount * entrySize % sectorSize)
		fail(ErrorKind::corrupt, "the base layout's partition entry count is unsupported");
	if (alignment < 4096 || alignment % 4096)
		fail(ErrorKind::corrupt, "the base layout's alignment is not a multiple of 4 KiB");
	if (entries.size() > entryCount)
		fail(ErrorKind::corrupt, "the base layout has more partitions than entries");
	const std::uint64_t tableSectors = entryCount * entrySize / sectorSize;
	std::uint64_t cursor = alignUp((2 + tableSectors) * sectorSize, alignment);
	for (Entry &entry : entries) {
		if (entry.imageBytes == 0)
			fail(ErrorKind::corrupt, "partition " + entry.name + " is empty");
		entry.start = cursor;
		entry.length = alignUp(entry.imageBytes, alignment);
		cursor += entry.length;
	}
	const std::uint64_t size = alignUp(cursor + (tableSectors + 1) * sectorSize, alignment);
	const std::uint64_t sectorCount = size / sectorSize;
	const std::uint64_t backupEntries = sectorCount - tableSectors - 1;
	const auto guid = guidBytes(diskGuid, "the system disk GUID");
	const auto table = partitionTable(entries, entryCount);
	const std::uint32_t tableCrc = crc32Of(table);

	DiskWriter disk(diskPath, options.reserveBytes);
	disk.data(protectiveMbr(sectorCount));
	disk.data(gptHeader(sectorCount, tableSectors, entryCount, guid, 1, sectorCount - 1, 2, tableCrc));
	disk.data(table);
	std::vector<std::byte> buffer(copyChunk);
	for (Entry &entry : entries) {
		disk.zerosTo(entry.start);
		disk.openPartition();
		for (std::uint64_t done = 0; done < entry.imageBytes;) {
			const auto piece = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), entry.imageBytes - done));
			entry.source->readAt(done, std::span(buffer).first(piece));
			disk.data(std::span(buffer).first(piece));
			done += piece;
		}
		disk.zeros(entry.length - entry.imageBytes);
		entry.sha256 = disk.closePartition();
		log(options, "staged " + entry.name + ": " + std::to_string(entry.imageBytes) + "/" +
				     std::to_string(entry.length) + " bytes at " + std::to_string(entry.start));
	}
	disk.zerosTo(backupEntries * sectorSize);
	disk.data(table);
	disk.data(gptHeader(sectorCount, tableSectors, entryCount, guid, sectorCount - 1, 1, backupEntries, tableCrc));
	if (disk.position() != size)
		fail(ErrorKind::corrupt, "the system disk's size does not add up");
	Assembled result;
	result.size = size;
	result.sha256 = disk.finish(size);
	result.placed = std::move(entries);
	log(options, "assembled the system disk: " + std::to_string(size) + " bytes, " +
			     std::to_string(result.placed.size()) + " partitions, sha256 " + result.sha256);
	return result;
}

// --- the release --------------------------------------------------------------

void writeFile(const fs::path &path, const std::string &content, std::uint64_t reserve)
{
	FileWriter out(path, reserve);
	out.write(std::as_bytes(std::span(content.data(), content.size())));
	out.finish(content.size());
}

void copyFile(const fs::path &from, const fs::path &to, std::uint64_t reserve)
{
	FileReader in(from);
	FileWriter out(to, reserve);
	std::vector<std::byte> buffer(copyChunk);
	for (std::uint64_t done = 0; done < in.size();) {
		const auto piece = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), in.size() - done));
		in.readAt(done, std::span(buffer).first(piece));
		out.write(std::span(buffer).first(piece));
		done += piece;
	}
	out.finish(in.size());
	std::error_code ignored;
	fs::last_write_time(to, fs::last_write_time(from, ignored), ignored);
}

// shutil.copytree with ignore_patterns(IGNORED): a name in IGNORED is left out
// at every depth; links are followed.
void copyTree(const fs::path &from, const fs::path &to, const std::vector<std::string> &ignored,
	std::uint64_t reserve)
{
	fs::create_directory(to);
	std::vector<fs::directory_entry> children;
	for (const auto &child : fs::directory_iterator(from))
		children.push_back(child);
	std::sort(children.begin(), children.end());
	for (const auto &child : children) {
		const std::string name = child.path().filename().string();
		if (std::find(ignored.begin(), ignored.end(), name) != ignored.end())
			continue;
		if (child.is_directory())
			copyTree(child.path(), to / name, ignored, reserve);
		else if (child.is_regular_file())
			copyFile(child.path(), to / name, reserve);
		else
			fail(ErrorKind::unsupported, "the base release holds " + name + ", which is not a file");
	}
}

// The numeric incremental of a fingerprint (brand/product/device:release/
// id/INCREMENTAL:type/tags), or 1 when it is not a number.
std::uint64_t buildNumber(const std::string &fingerprint)
{
	for (std::size_t slash = fingerprint.find('/'); slash != std::string::npos;
	     slash = fingerprint.find('/', slash + 1)) {
		std::size_t at = slash + 1;
		std::uint64_t value = 0;
		while (at < fingerprint.size() && at - slash <= 10 && fingerprint[at] >= '0' && fingerprint[at] <= '9')
			value = value * 10 + static_cast<std::uint64_t>(fingerprint[at++] - '0');
		const std::size_t digits = at - slash - 1;
		if (digits < 1 || digits > 10 || at >= fingerprint.size() || fingerprint[at] != ':')
			continue;
		if (std::count(fingerprint.begin() + static_cast<std::ptrdiff_t>(at), fingerprint.end(), '/') != 1)
			continue;
		return value > 0 ? value : 1;
	}
	return 1;
}

bool validReleaseId(const std::string &id)
{
	if (id.empty() || id.size() > 64 || !id.starts_with("unsigned-proof-"))
		return false;
	for (std::size_t n = 0; n < id.size(); ++n) {
		const char c = id[n];
		const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (!alnum && (n == 0 || (c != '.' && c != '_' && c != '-')))
			return false;
	}
	return true;
}

// A bundle file, relative to the bundle and inside it.
fs::path bundleFile(const fs::path &bundle, const std::string &file)
{
	const fs::path relative(file);
	if (file.empty() || relative.is_absolute())
		fail(ErrorKind::corrupt, "the bundle names a partition file outside it: " + file);
	for (const auto &part : relative)
		if (part == "..")
			fail(ErrorKind::corrupt, "the bundle names a partition file outside it: " + file);
	return bundle / relative;
}

} // namespace

PathTResult assemblePathT(const fs::path &bundleIn, const fs::path &baseIn, const fs::path &outputIn,
	const PathTOptions &options)
{
	const fs::path bundle = fs::absolute(bundleIn).lexically_normal();
	const fs::path base = fs::absolute(baseIn).lexically_normal();
	const fs::path output = fs::absolute(outputIn).lexically_normal();
	json::Value manifestValue = readObject(bundle / "bundle.json", "bundle manifest");
	json::Value baseManifestValue = readObject(base / "release-manifest.json", "release manifest");
	json::Value layoutValue = readObject(base / "guest/partition-layout.json", "partition layout");
	const json::Object &manifest = *json::object(manifestValue);
	const json::Object &baseManifest = *json::object(baseManifestValue);
	const json::Object &layout = *json::object(layoutValue);
	if (fs::exists(fs::symlink_status(output)))
		fail(ErrorKind::io, "output already exists: " + output.string());

	const json::Value path = get(manifest, "path");
	const json::Value suggested =
		json::object(path) != nullptr ? get(*json::object(path), "suggested") : json::Value{};
	const std::string *suggestedText = json::string(suggested);
	if ((suggestedText == nullptr || *suggestedText != "T") && !options.force)
		fail(ErrorKind::unsupported, "the bundle suggests path " +
						     (suggestedText != nullptr ? "'" + *suggestedText + "'" : std::string("None")) +
						     ", not T (force overrides)");

	std::vector<std::pair<std::string, const json::Object *>> bundleParts;
	if (const json::Value *list = json::find(manifest, "partitions"); list != nullptr && json::array(*list))
		for (const auto &item : *json::array(*list))
			if (const json::Object *o = json::object(item))
				bundleParts.emplace_back(text(*o, "name", "a bundle partition"), o);
	const auto bundlePart = [&](std::string_view name) -> const json::Object * {
		const json::Object *found = nullptr;
		for (const auto &[n, o] : bundleParts)
			if (n == name)
				found = o; // the last one, as a dict comprehension keeps
		return found;
	};
	if (bundlePart("system") == nullptr)
		fail(ErrorKind::notFound, "the bundle has no system partition");

	const std::string layoutLabel = "the partition layout";
	const json::Object &systemDisk = member(layout, "system_disk", layoutLabel);
	const json::Value *layoutParts = json::find(systemDisk, "partitions");
	if (layoutParts == nullptr || json::array(*layoutParts) == nullptr)
		fail(ErrorKind::corrupt, "the partition layout has no partitions");
	std::vector<Entry> entries;
	for (const auto &item : *json::array(*layoutParts)) {
		const json::Object *o = json::object(item);
		if (o == nullptr)
			fail(ErrorKind::corrupt, "a layout partition is not an object");
		Entry entry;
		entry.name = text(*o, "name", "a layout partition");
		entry.typeGuid = text(*o, "type_guid", "partition " + entry.name);
		entry.uniqueGuid = text(*o, "unique_guid", "partition " + entry.name);
		entry.start = integer(*o, "start_bytes", "partition " + entry.name);
		entry.imageBytes = integer(*o, "image_bytes", "partition " + entry.name);
		entries.push_back(std::move(entry));
	}
	std::vector<std::string> missing;
	for (const auto name : basePartitions)
		if (std::none_of(entries.begin(), entries.end(), [&](const Entry &e) { return e.name == name; }))
			missing.emplace_back(name);
	if (!missing.empty()) {
		std::string names;
		for (const auto &name : missing)
			names += (names.empty() ? "" : ", ") + name;
		fail(ErrorKind::unsupported, "the base release lacks " + names);
	}

	const fs::path work = output.parent_path() / ("." + output.filename().string() + ".work");
	std::error_code ignored;
	fs::remove_all(work, ignored);
	try {
		fs::create_directories(work);
		FileReader baseDisk(base / "guest/system.img");
		std::vector<std::unique_ptr<Reader>> readers;
		json::Object chosen;
		std::vector<std::string> ext4;
		std::vector<std::string> dropped;
		// The partitions the bundle's system carries inside itself (a GSI's).
		std::vector<std::string> carried;
		if (const json::Value *list = json::find(*bundlePart("system"), "carries"); list != nullptr && json::array(*list))
			for (const auto &item : *json::array(*list))
				if (const std::string *name = json::string(item))
					carried.push_back(*name);
		for (Entry &entry : entries) {
			if (entry.start + entry.imageBytes > baseDisk.size())
				fail(ErrorKind::truncated, "system.img ends inside a partition");
			readers.push_back(std::make_unique<SliceReader>(baseDisk, entry.start, entry.imageBytes, entry.name));
			entry.source = readers.back().get();
		}
		for (const auto name : basePartitions)
			json::set(chosen, std::string(name), "base");
		const auto entryNamed = [&](std::string_view name) -> Entry & {
			return *std::find_if(entries.begin(), entries.end(), [&](const Entry &e) { return e.name == name; });
		};
		for (const auto name : fromBundle) {
			Entry &entry = entryNamed(name);
			if (const json::Object *part = bundlePart(name)) {
				const fs::path file = bundleFile(bundle, text(*part, "file", "bundle partition " + std::string(name)));
				readers.push_back(std::make_unique<FileReader>(file));
				const std::string filesystem = filesystemOf(*readers.back());
				if (filesystem != "erofs" && filesystem != "ext4")
					fail(ErrorKind::unsupported, "the bundle's " + std::string(name) + " holds no file system");
				if (filesystem == "ext4")
					ext4.emplace_back(name);
				entry.source = readers.back().get();
				entry.imageBytes = readers.back()->size();
				json::set(chosen, std::string(name), "bundle (" + filesystem + ")");
			} else if (std::find(carried.begin(), carried.end(), name) != carried.end()) {
				// Never mounted: its slot holds an empty file system.
				readers.push_back(std::make_unique<MemoryReader>(emptyErofs(), "empty-" + std::string(name)));
				entry.source = readers.back().get();
				entry.imageBytes = readers.back()->size();
				dropped.emplace_back(name);
				json::set(chosen, std::string(name), "inside system");
			} else if (name != "system" && options.emptyMissing) {
				readers.push_back(std::make_unique<MemoryReader>(emptyErofs(), "empty-" + std::string(name)));
				entry.source = readers.back().get();
				entry.imageBytes = readers.back()->size();
				json::set(chosen, std::string(name), "empty");
			}
		}
		const bool patched = !ext4.empty() || !dropped.empty();
		if (patched) {
			Entry &initBoot = entryNamed("init_boot");
			readers.push_back(std::make_unique<MemoryReader>(
				patchInitBoot(*initBoot.source, ext4, dropped), "init_boot-fstab"));
			initBoot.source = readers.back().get();
			initBoot.imageBytes = readers.back()->size();
			const auto joined = [](const std::vector<std::string> &names) {
				std::string text;
				for (const auto &name : names)
					text += (text.empty() ? "" : ", ") + name;
				return text;
			};
			std::string changes;
			if (!ext4.empty())
				changes = "with ext4 " + joined(ext4);
			if (!dropped.empty())
				changes += (changes.empty() ? "" : " and ") + std::string("without ") + joined(dropped);
			json::set(chosen, "init_boot", "base, fstab " + changes);
		}

		const fs::path staged = work / "release";
		std::vector<std::string> skip{"guest", "release-manifest.json"};
		if (patched)
			skip.emplace_back("root");
		log(options, "copying the base release");
		copyTree(base, staged, skip, options.reserveBytes);
		fs::create_directory(staged / "guest");
		const auto assembled = assembleDisk(std::move(entries), integer(systemDisk, "alignment_bytes", "the system disk"),
			integer(systemDisk, "partition_entry_count", "the system disk"),
			text(systemDisk, "disk_guid", "the system disk"), staged / "guest/system.img", options);

		json::Object layoutPartitions;
		json::Array partitionList;
		for (const Entry &entry : assembled.placed) {
			partitionList.push_back(json::Object{
				{"name", entry.name},
				{"start_bytes", entry.start},
				{"size_bytes", entry.length},
				{"image_bytes", entry.imageBytes},
				{"sha256", entry.sha256},
				{"type_guid", entry.typeGuid},
				{"unique_guid", entry.uniqueGuid},
			});
		}
		const json::Value *dataDisk = json::find(layout, "data_disk");
		if (dataDisk == nullptr || json::object(*dataDisk) == nullptr)
			fail(ErrorKind::corrupt, "the partition layout has no data disk");
		const json::Value newLayout = json::Object{
			{"schema_version", std::uint64_t{2}},
			{"sector_size", sectorSize},
			{"system_disk",
				json::Object{
					{"size_bytes", assembled.size},
					{"sha256", assembled.sha256},
					{"alignment_bytes", integer(systemDisk, "alignment_bytes", "the system disk")},
					{"partition_entry_count", integer(systemDisk, "partition_entry_count", "the system disk")},
					{"disk_guid", text(systemDisk, "disk_guid", "the system disk")},
					{"partitions", std::move(partitionList)},
				}},
			{"data_disk", *dataDisk},
		};
		const std::string layoutText = json::dump(newLayout);
		writeFile(staged / "guest/partition-layout.json", layoutText, options.reserveBytes);

		json::Object android;
		if (const json::Value *a = json::find(manifest, "android"); a != nullptr && json::object(*a))
			android = *json::object(*a);
		const std::string systemSha = text(*bundlePart("system"), "sha256", "the bundle's system");
		const std::string releaseId =
			options.releaseId.empty() ? "unsigned-proof-firmarium-" + systemSha.substr(0, 12) : options.releaseId;
		if (!validReleaseId(releaseId))
			fail(ErrorKind::corrupt, "release ID '" + releaseId +
							 "' must match ^[a-z0-9][a-z0-9._-]{0,63}$ and start unsigned-proof-");
		json::Object out = baseManifest;
		json::set(out, "acceptance", "unsigned-proof");
		json::set(out, "release_id", releaseId);
		json::set(out, "directory_name", output.filename().string());
		const json::Value fingerprintValue = get(android, "fingerprint");
		const std::string fingerprint =
			truthy(fingerprintValue) && json::string(fingerprintValue) ? *json::string(fingerprintValue) : "unknown";
		if (json::find(out, "android") == nullptr)
			json::set(out, "android", json::Object{});
		json::Object *outAndroid = json::object(*json::find(out, "android"));
		if (outAndroid == nullptr)
			fail(ErrorKind::corrupt, "the release manifest's android is not an object");
		json::Value patch = get(android, "security_patch");
		if (!truthy(patch))
			patch = json::find(*outAndroid, "security_patch") != nullptr ? get(*outAndroid, "security_patch") : json::Value("");
		json::set(*outAndroid, "fingerprint", fingerprint);
		json::set(*outAndroid, "build_number", buildNumber(fingerprint));
		json::set(*outAndroid, "security_patch", patch);
		json::set(*outAndroid, "signed", false);
		if (truthy(get(android, "sdk")))
			json::set(*outAndroid, "sdk", get(android, "sdk"));
		json::erase(*outAndroid, "build_id");
		json::erase(*outAndroid, "product");
		if (patched) {
			json::erase(out, "root");
			json::Array kept;
			if (const json::Value *inventory = json::find(out, "inventory"); inventory != nullptr && json::array(*inventory))
				for (const auto &item : *json::array(*inventory)) {
					const json::Object *o = json::object(item);
					const json::Value itemPath = o != nullptr ? get(*o, "path") : json::Value{};
					const std::string *p = json::string(itemPath);
					if (p == nullptr || !p->starts_with("root/"))
						kept.push_back(item);
				}
			json::set(out, "inventory", std::move(kept));
		}
		if (json::find(out, "producer") == nullptr)
			json::set(out, "producer", json::Object{});
		json::Object *producer = json::object(*json::find(out, "producer"));
		if (producer == nullptr)
			fail(ErrorKind::corrupt, "the release manifest's producer is not an object");
		const json::Value source = get(manifest, "source");
		json::set(*producer, "firmarium_path_t",
			json::Object{
				{"base_release_id", get(baseManifest, "release_id")},
				{"bundle_source", json::object(source) ? get(*json::object(source), "name") : json::Value{}},
				{"partitions", chosen},
			});
		if (json::Value *inventory = json::find(out, "inventory"); inventory != nullptr)
			if (auto *items = std::get_if<json::Array>(&inventory->v))
				for (auto &item : *items) {
					json::Object *o = json::object(item);
					if (o == nullptr)
						continue;
					const json::Value itemPath = get(*o, "path");
					const std::string *name = json::string(itemPath);
					if (name == nullptr)
						continue;
					if (*name == "guest/system.img")
						json::set(*o, "size", assembled.size);
					else if (*name == "guest/partition-layout.json")
						json::set(*o, "size", static_cast<std::uint64_t>(layoutText.size()));
					else
						continue;
					json::erase(*o, "sha256");
				}
		writeFile(staged / "release-manifest.json", json::dump(out), options.reserveBytes);

		json::Object summaryAndroid;
		for (const char *key : {"release", "sdk", "fingerprint", "model"})
			summaryAndroid.emplace_back(key, get(android, key));
		const json::Value summary = json::Object{
			{"release_id", releaseId},
			{"base_release_id", get(baseManifest, "release_id")},
			{"android", summaryAndroid},
			{"partitions", chosen},
			{"system_disk_sha256", assembled.sha256},
		};
		writeFile(staged / "firmarium-path-t.json", json::dump(summary), options.reserveBytes);
		readers.clear();
		fs::rename(staged, output);
		fs::remove_all(work, ignored);
		return PathTResult{output, releaseId, assembled.sha256};
	} catch (...) {
		fs::remove_all(work, ignored);
		throw;
	}
}

} // namespace firmarium
