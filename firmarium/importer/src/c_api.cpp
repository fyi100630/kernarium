// SPDX-License-Identifier: GPL-2.0-or-later
#include "firmarium/importer.h"

#include <cstring>
#include <exception>
#include <functional>
#include <string>

#include "firmarium/importer.hpp"
#include "firmarium/path_t.hpp"

namespace {

struct Cancelled {};

void copyOut(char *out, std::size_t size, const std::string &text)
{
	if (out == nullptr || size == 0)
		return;
	const std::size_t n = std::min(size - 1, text.size());
	std::memcpy(out, text.data(), n);
	out[n] = '\0';
}

// Run BODY, mapping its exceptions to the C result codes.
template <typename Body> int guarded(char *error, std::size_t errorSize, const char *what, Body body)
{
	try {
		body();
		return FIRMARIUM_IMPORT_OK;
	} catch (const Cancelled &) {
		copyOut(error, errorSize, std::string("the ") + what + " was cancelled");
		return FIRMARIUM_IMPORT_CANCELLED;
	} catch (const firmarium::ImportError &e) {
		copyOut(error, errorSize, std::string(firmarium::errorKindName(e.kind())) + ": " + e.what());
		return 10 + static_cast<int>(e.kind());
	} catch (const std::exception &e) {
		copyOut(error, errorSize, e.what());
		return FIRMARIUM_IMPORT_INTERNAL;
	}
}

std::function<void(std::string_view)> logger(firmarium_import_log log, void *context)
{
	if (log == nullptr)
		return {};
	return [log, context](std::string_view line) {
		const std::string text(line);
		if (log(context, text.c_str()) != 0)
			throw Cancelled {};
	};
}

} // namespace

extern "C" int firmarium_import(const char *firmware, const char *bundle, const char *transferList,
	uint64_t reserveBytes, firmarium_import_log log, void *context, char *manifest, size_t manifestSize,
	char *error, size_t errorSize)
{
	copyOut(error, errorSize, "");
	copyOut(manifest, manifestSize, "");
	if (firmware == nullptr || bundle == nullptr) {
		copyOut(error, errorSize, "firmware and bundle paths are required");
		return FIRMARIUM_IMPORT_IO;
	}
	firmarium::ImportOptions options;
	if (transferList != nullptr)
		options.transferList = transferList;
	options.reserveBytes = reserveBytes;
	options.log = logger(log, context);
	return guarded(error, errorSize, "import", [&] {
		const auto path = firmarium::importFirmware(firmware, bundle, options);
		copyOut(manifest, manifestSize, path.string());
	});
}

extern "C" int firmarium_assemble_path_t(const char *bundle, const char *base, const char *output,
	unsigned flags, const char *releaseId, uint64_t reserveBytes, firmarium_import_log log, void *context,
	char *release, size_t releaseSize, char *error, size_t errorSize)
{
	copyOut(error, errorSize, "");
	copyOut(release, releaseSize, "");
	if (bundle == nullptr || base == nullptr || output == nullptr) {
		copyOut(error, errorSize, "bundle, base and output paths are required");
		return FIRMARIUM_IMPORT_IO;
	}
	firmarium::PathTOptions options;
	options.emptyMissing = (flags & FIRMARIUM_PATH_T_EMPTY_MISSING) != 0;
	options.force = (flags & FIRMARIUM_PATH_T_FORCE) != 0;
	if (releaseId != nullptr)
		options.releaseId = releaseId;
	options.reserveBytes = reserveBytes;
	options.log = logger(log, context);
	return guarded(error, errorSize, "assembly", [&] {
		const auto result = firmarium::assemblePathT(bundle, base, output, options);
		copyOut(release, releaseSize, result.releaseId);
	});
}
