// SPDX-License-Identifier: GPL-2.0-or-later
#include "fs.hpp"

#include <algorithm>
#include <array>

#include "bytes.hpp"

namespace firmarium {

namespace {

std::vector<std::string> split(std::string_view path)
{
	std::vector<std::string> parts;
	std::size_t i = 0;
	while (i < path.size()) {
		while (i < path.size() && path[i] == '/')
			++i;
		std::size_t j = i;
		while (j < path.size() && path[j] != '/')
			++j;
		if (j > i)
			parts.emplace_back(path.substr(i, j - i));
		i = j;
	}
	return parts;
}

} // namespace

std::optional<std::uint64_t> FileSystem::resolve(std::string_view path) const
{
	std::vector<std::string> pending = split(path);
	std::reverse(pending.begin(), pending.end());
	std::vector<std::uint64_t> stack {rootNode()};
	int links = 0;
	while (!pending.empty()) {
		const std::string part = pending.back();
		pending.pop_back();
		if (part == ".")
			continue;
		if (part == "..") {
			if (stack.size() > 1)
				stack.pop_back();
			continue;
		}
		const std::uint64_t dir = stack.back();
		if (info(dir).type != NodeType::directory)
			return std::nullopt;
		std::optional<std::uint64_t> child;
		for (const DirEntry &entry : list(dir)) {
			if (entry.name == part) {
				child = entry.node;
				break;
			}
		}
		if (!child)
			return std::nullopt;
		const NodeInfo childInfo = info(*child);
		if (childInfo.type == NodeType::symlink) {
			if (++links > 32 || childInfo.size > 4096)
				return std::nullopt;
			const std::vector<std::byte> target = readNode(*child, 4096);
			const std::string_view text = bytes::asText(target);
			std::vector<std::string> parts = split(text);
			if (!text.empty() && text.front() == '/')
				stack.resize(1);
			for (auto it = parts.rbegin(); it != parts.rend(); ++it)
				pending.push_back(*it);
			continue;
		}
		stack.push_back(*child);
	}
	return stack.back();
}

std::optional<std::vector<std::byte>> FileSystem::readFile(std::string_view path, std::uint64_t limit) const
{
	const std::optional<std::uint64_t> node = resolve(path);
	if (!node)
		return std::nullopt;
	const NodeInfo i = info(*node);
	if (i.type != NodeType::regular || i.size > limit)
		return std::nullopt;
	return readNode(*node, limit);
}

std::vector<std::string> FileSystem::listDirectory(std::string_view path) const
{
	std::vector<std::string> names;
	const std::optional<std::uint64_t> node = resolve(path);
	if (!node || info(*node).type != NodeType::directory)
		return names;
	for (const DirEntry &entry : list(*node))
		if (entry.name != "." && entry.name != "..")
			names.push_back(entry.name);
	return names;
}

std::unique_ptr<FileSystem> openFileSystem(const Reader &reader)
{
	if (reader.size() < 2048)
		return nullptr;
	std::array<std::byte, 64> sb {};
	reader.readAt(1024, sb);
	if (bytes::le32(sb, 0) == 0xe0f5e1e2u)
		return openErofs(reader);
	if (bytes::le16(sb, 56) == 0xef53u)
		return openExt4(reader);
	return nullptr;
}

} // namespace firmarium
