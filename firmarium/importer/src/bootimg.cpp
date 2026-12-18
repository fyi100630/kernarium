// SPDX-License-Identifier: GPL-2.0-or-later
// Android boot images (header versions 0 to 4, vendor_boot 3 and 4) and
// newc cpio ramdisks.
#include <array>

#include "archive.hpp"
#include "bytes.hpp"

namespace firmarium {

using namespace bytes;

bool isBootImage(const Reader &reader)
{
	if (reader.size() < 1648)
		return false;
	std::array<std::byte, 8> m {};
	reader.readAt(0, m);
	return equals(m, 0, "ANDROID!") || equals(m, 0, "VNDRBOOT");
}

std::vector<std::byte> bootImageRamdisk(const Reader &boot)
{
	auto align = [](std::uint64_t v, std::uint64_t a) { return (v + a - 1) / a * a; };
	if (boot.size() >= 2112) {
		const std::vector<std::byte> v = boot.read(0, 2112);
		if (equals(v, 0, "VNDRBOOT")) {
			// vendor_boot v3/v4: page_size at 12, vendor_ramdisk_size at 24,
			// header_size at 2096; the ramdisks start on the page after the
			// header (v4's table of several ramdisks covers the same bytes).
			const std::uint32_t pageSize = v.size() ? le32(v, 12) : 0;
			const std::uint32_t ramdiskSize = le32(v, 24);
			const std::uint32_t headerSize = le32(v, 2096);
			if (pageSize == 0)
				fail(ErrorKind::corrupt, boot.name() + ": vendor_boot page size 0");
			return boot.read(align(headerSize, pageSize), ramdiskSize);
		}
	}
	const std::vector<std::byte> h = boot.read(0, 1648);
	const std::uint32_t version = le32(h, 40);
	if (version >= 3) {
		const std::uint32_t kernelSize = le32(h, 8);
		const std::uint32_t ramdiskSize = le32(h, 12);
		const std::uint64_t at = 4096 + align(kernelSize, 4096);
		return boot.read(at, ramdiskSize);
	}
	const std::uint32_t kernelSize = le32(h, 8);
	const std::uint32_t ramdiskSize = le32(h, 16);
	const std::uint32_t pageSize = le32(h, 36);
	if (pageSize < 2048 || pageSize > 65536)
		fail(ErrorKind::corrupt, boot.name() + ": boot image page size out of range");
	const std::uint64_t at = pageSize + align(kernelSize, pageSize);
	return boot.read(at, ramdiskSize);
}

std::vector<std::pair<std::string, std::vector<std::byte>>> readCpio(std::span<const std::byte> a,
	const std::function<bool(const std::string &)> &pick)
{
	std::vector<std::pair<std::string, std::vector<std::byte>>> out;
	std::size_t at = 0;
	auto hex = [&](std::size_t off) {
		std::uint32_t v = 0;
		for (std::size_t i = 0; i < 8; ++i) {
			const char c = static_cast<char>(a[at + off + i]);
			v <<= 4;
			if (c >= '0' && c <= '9')
				v |= static_cast<std::uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f')
				v |= static_cast<std::uint32_t>(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F')
				v |= static_cast<std::uint32_t>(c - 'A' + 10);
			else
				fail(ErrorKind::corrupt, "cpio: bad header digit");
		}
		return v;
	};
	while (at + 110 <= a.size()) {
		if (!equals(a, at, "070701") && !equals(a, at, "070702")) {
			// Concatenated archives may be padded with zeros.
			if (a[at] == std::byte {0}) {
				++at;
				continue;
			}
			fail(ErrorKind::badMagic, "cpio: not a newc archive");
		}
		const std::uint32_t mode = hex(14);
		const std::uint32_t fileSize = hex(54);
		const std::uint32_t nameSize = hex(94);
		if (at + 110 + nameSize > a.size())
			fail(ErrorKind::truncated, "cpio: name runs past the archive");
		std::string name(asText(a.subspan(at + 110, nameSize)));
		name = name.substr(0, name.find('\0'));
		std::size_t data = (at + 110 + nameSize + 3) & ~std::size_t {3};
		if (data + fileSize > a.size())
			fail(ErrorKind::truncated, "cpio: file runs past the archive");
		if (name == "TRAILER!!!") {
			at = (data + fileSize + 3) & ~std::size_t {3};
			continue; // another archive may follow
		}
		if ((mode & 0170000) == 0100000 && pick(name))
			out.emplace_back(name, std::vector<std::byte>(a.begin() + static_cast<std::ptrdiff_t>(data),
					a.begin() + static_cast<std::ptrdiff_t>(data + fileSize)));
		at = (data + fileSize + 3) & ~std::size_t {3};
	}
	return out;
}

} // namespace firmarium
