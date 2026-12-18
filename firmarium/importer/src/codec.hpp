// SPDX-License-Identifier: GPL-2.0-or-later
// Decompressing streams and the LZ4 block decoder.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "io.hpp"

namespace firmarium {

enum class Compression { none, gzip, zlib, deflate, xz, bzip2, brotli, lz4, zstd };

[[nodiscard]] std::string_view compressionName(Compression c) noexcept;

// The compression a stream starts with, from its magic bytes. Brotli and raw
// deflate have none and are never detected.
[[nodiscard]] Compression detectCompression(std::span<const std::byte> head) noexcept;

// A stream decoding BASE. The returned stream keeps a reference to BASE.
std::unique_ptr<Stream> decompress(Compression compression, Stream &base);

// Decode one raw LZ4 block from SRC, appending to OUT. Matches may reach
// back into OUT's earlier bytes (a linked frame's history or a dictionary).
// Decoding stops once OUT holds LIMIT bytes, so a partial decode of a block
// whose input carries trailing padding still succeeds. Returns the bytes
// appended.
std::size_t lz4DecodeBlock(std::span<const std::byte> src, std::vector<std::byte> &out,
	std::size_t limit);

} // namespace firmarium
