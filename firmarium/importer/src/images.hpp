// SPDX-License-Identifier: GPL-2.0-or-later
// Partition-image formats: Android sparse images, super (dynamic
// partitions), A/B OTA payloads and block-based OTA transfer lists.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "io.hpp"

namespace firmarium {

[[nodiscard]] bool isSparseImage(const Reader &reader);
// Expand a sparse image into a new raw file at OUT; returns its size.
std::uint64_t unsparse(const Reader &sparse, const std::filesystem::path &out, std::uint64_t reserveBytes);

[[nodiscard]] bool isSuperImage(const Reader &reader);

struct LogicalPartition {
	std::string name;   // with its slot suffix, as the metadata names it
	std::uint64_t size = 0;
	struct Extent {
		std::uint64_t sectors;
		bool zero;
		std::uint64_t sector; // on the super device, for a linear extent
	};
	std::vector<Extent> extents;
};

// The partitions of slot 0's metadata.
std::vector<LogicalPartition> readSuperPartitions(const Reader &super);
// Write one logical partition of SUPER as a raw image.
void extractLogicalPartition(const Reader &super, const LogicalPartition &partition,
	const std::filesystem::path &out, std::uint64_t reserveBytes);

[[nodiscard]] bool isPayload(const Reader &reader);

struct PayloadPartition {
	std::string name;
	std::uint64_t size = 0;
};

// Partitions of a full A/B OTA payload. An incremental payload throws
// `unsupported`.
std::vector<PayloadPartition> readPayloadPartitions(const Reader &payload);
// Write the partitions WANTED returns true for; OUT_FOR names each file.
void extractPayload(const Reader &payload, const std::function<bool(const std::string &)> &wanted,
	const std::function<std::filesystem::path(const std::string &)> &outFor, std::uint64_t reserveBytes);

// Apply a block-based OTA's transfer list to its (already decompressed)
// new-data stream, writing a raw image. Incremental commands throw
// `unsupported`.
std::uint64_t applyTransferList(const std::string &transferList, Stream &newData,
	const std::filesystem::path &out, std::uint64_t reserveBytes);

} // namespace firmarium
