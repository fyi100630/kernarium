// SPDX-License-Identifier: GPL-2.0-or-later
// Firmarium importer: turn an Android firmware file into a Guest Bundle.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace firmarium {

enum class ErrorKind {
	io,          // the host refused a read or write
	truncated,   // the input ends inside a structure
	badMagic,    // the input is not the format it was opened as
	corrupt,     // a structure's fields contradict each other
	unsupported, // a valid input this importer does not handle
	noSpace,     // the destination lacks room for the output
	notFound,    // the input holds no Android system
};

[[nodiscard]] std::string_view errorKindName(ErrorKind kind) noexcept;

class ImportError : public std::runtime_error {
public:
	ImportError(ErrorKind kind, const std::string &message)
		: std::runtime_error(message), kind_(kind)
	{
	}
	[[nodiscard]] ErrorKind kind() const noexcept { return kind_; }

private:
	ErrorKind kind_;
};

struct ImportOptions {
	// Sidecar transfer list for an OTA system.new.dat(.br) given alone.
	std::filesystem::path transferList;
	// Directory for intermediate files; the bundle's parent when empty.
	std::filesystem::path scratchDirectory;
	// Bytes the import must leave free on the destination volume.
	std::uint64_t reserveBytes = 256ull << 20;
	// Progress and notes, one line each; may be empty.
	std::function<void(std::string_view)> log;
};

// Import FIRMWARE into a new Guest Bundle directory BUNDLE (which must not
// exist). Returns the bundle manifest's path. Throws ImportError.
std::filesystem::path importFirmware(const std::filesystem::path &firmware,
	const std::filesystem::path &bundle, const ImportOptions &options);

} // namespace firmarium
