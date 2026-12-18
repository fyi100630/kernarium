// SPDX-License-Identifier: GPL-2.0-or-later
#include "firmarium/importer.h"

#include <cstring>
#include <exception>
#include <string>

#include "firmarium/importer.hpp"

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
	if (log != nullptr)
		options.log = [&](std::string_view line) {
			const std::string text(line);
			if (log(context, text.c_str()) != 0)
				throw Cancelled {};
		};
	try {
		const auto path = firmarium::importFirmware(firmware, bundle, options);
		copyOut(manifest, manifestSize, path.string());
		return FIRMARIUM_IMPORT_OK;
	} catch (const Cancelled &) {
		copyOut(error, errorSize, "the import was cancelled");
		return FIRMARIUM_IMPORT_CANCELLED;
	} catch (const firmarium::ImportError &e) {
		copyOut(error, errorSize, std::string(firmarium::errorKindName(e.kind())) + ": " + e.what());
		return 10 + static_cast<int>(e.kind());
	} catch (const std::exception &e) {
		copyOut(error, errorSize, e.what());
		return FIRMARIUM_IMPORT_INTERNAL;
	}
}
