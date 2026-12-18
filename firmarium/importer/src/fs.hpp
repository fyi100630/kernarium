// SPDX-License-Identifier: GPL-2.0-or-later
// Read-only access to files inside an ext4 or EROFS partition image.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "io.hpp"

namespace firmarium {

enum class NodeType { regular, directory, symlink, other };

struct NodeInfo {
	NodeType type = NodeType::other;
	std::uint64_t size = 0;
	std::uint32_t mode = 0; // permission and special bits (07777)
	std::uint32_t uid = 0;
	std::uint32_t gid = 0;
};

struct ExtendedAttribute {
	std::string name; // with its namespace prefix ("security.selinux")
	std::vector<std::byte> value;
};

struct DirEntry {
	std::string name;
	std::uint64_t node = 0;
};

class FileSystem {
public:
	virtual ~FileSystem() = default;
	[[nodiscard]] virtual std::string type() const = 0;
	[[nodiscard]] virtual std::uint64_t rootNode() const = 0;
	[[nodiscard]] virtual NodeInfo info(std::uint64_t node) const = 0;
	// The node's data, at most LIMIT bytes (a directory's raw records are not
	// read through this).
	[[nodiscard]] virtual std::vector<std::byte> readNode(std::uint64_t node, std::uint64_t limit) const = 0;
	[[nodiscard]] virtual std::vector<DirEntry> list(std::uint64_t directory) const = 0;
	// The node's extended attributes; a reader that does not read them
	// returns none.
	[[nodiscard]] virtual std::vector<ExtendedAttribute> attributes(std::uint64_t) const { return {}; }

	// Resolve PATH (absolute, '/'-separated) following symbolic links inside
	// the image; nullopt when a component is missing.
	[[nodiscard]] std::optional<std::uint64_t> resolve(std::string_view path) const;
	// A regular file's bytes, or nullopt when PATH is missing, not a regular
	// file, or larger than LIMIT.
	[[nodiscard]] std::optional<std::vector<std::byte>> readFile(std::string_view path,
		std::uint64_t limit = 16u << 20) const;
	// Names in a directory, or empty when PATH is not one.
	[[nodiscard]] std::vector<std::string> listDirectory(std::string_view path) const;
};

// Open READER as ext4 or EROFS; nullptr when it is neither. The reader must
// outlive the result.
std::unique_ptr<FileSystem> openFileSystem(const Reader &reader);

std::unique_ptr<FileSystem> openExt4(const Reader &reader);
std::unique_ptr<FileSystem> openErofs(const Reader &reader);

} // namespace firmarium
