// SPDX-License-Identifier: GPL-2.0-or-later
// Archive containers firmware ships in: ZIP, tar (Odin .tar.md5, factory
// .tgz), Android boot images and their newc cpio ramdisks.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "io.hpp"

namespace firmarium {

[[nodiscard]] bool isZip(const Reader &reader);

struct ZipEntry {
	std::string name;
	std::uint16_t method = 0;
	std::uint64_t compressedSize = 0;
	std::uint64_t size = 0;
	std::uint64_t localHeader = 0;
	bool encrypted = false;
};

std::vector<ZipEntry> readZipDirectory(const Reader &zip);
// A stream of ENTRY's uncompressed bytes. Keeps references to ZIP and an
// internal raw stream; the returned object owns both streams.
std::unique_ptr<Stream> openZipEntry(const Reader &zip, const ZipEntry &entry);

[[nodiscard]] bool isTar(std::span<const std::byte> firstBlock);

struct TarEntry {
	std::string name;
	std::uint64_t size = 0;
	bool regular = false;
};

// Walk a tar stream: VISIT gets each entry and a stream of exactly its
// bytes, which it may leave partly read. Stops at the end-of-archive marker
// or at trailing data that is not a header (an Odin .md5 line).
void walkTar(Stream &tar, const std::function<void(const TarEntry &, Stream &)> &visit);

[[nodiscard]] bool isBootImage(const Reader &reader);

// The (still compressed) ramdisk of a boot, init_boot, vendor_boot or
// recovery image; empty when there is none.
std::vector<std::byte> bootImageRamdisk(const Reader &boot);

// Regular files of a newc cpio archive whose names PICK accepts.
std::vector<std::pair<std::string, std::vector<std::byte>>> readCpio(std::span<const std::byte> archive,
	const std::function<bool(const std::string &)> &pick);

} // namespace firmarium
