// SPDX-License-Identifier: GPL-2.0-or-later
// Firmarium Path T assembler: a Guest Bundle's system on an Andarium release.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

#include "firmarium/importer.hpp"

namespace firmarium {

struct PathTOptions {
	// A system_ext or product the bundle lacks: the base's (false) or an
	// empty EROFS file system (true, for a system that carries them inside).
	bool emptyMissing = false;
	// Build even when the bundle does not suggest path T.
	bool force = false;
	// The proof's release ID; "unsigned-proof-firmarium-<12 hex of the
	// system's SHA-256>" when empty.
	std::string releaseId;
	// Bytes the assembly must leave free on the destination volume.
	std::uint64_t reserveBytes = 256ull << 20;
	// Progress and notes, one line each; may be empty.
	std::function<void(std::string_view)> log;
};

struct PathTResult {
	std::filesystem::path release;
	std::string releaseId;
	std::string systemDiskSha256;
};

// Write the new release directory OUTPUT (which must not exist) from the
// Guest Bundle BUNDLE and the installed or staged Andarium release BASE: the
// output of firmarium/tools/path-t-release.py, byte for byte, with the base
// layout's own geometry and partition GUIDs in place of the disk policy.
// Throws ImportError; a failed assembly leaves no OUTPUT.
PathTResult assemblePathT(const std::filesystem::path &bundle,
	const std::filesystem::path &base, const std::filesystem::path &output,
	const PathTOptions &options);

} // namespace firmarium
