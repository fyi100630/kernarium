// SPDX-License-Identifier: GPL-2.0-or-later
// firmarium-import: turn an Android firmware file into a Guest Bundle.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "firmarium/importer.hpp"

namespace {

int usage()
{
	std::fputs("usage: firmarium-import [--transfer-list FILE] [--reserve-mib N] [--quiet] FIRMWARE BUNDLE\n"
		   "\n"
		   "Import FIRMWARE (system.img, super.img, payload.bin, an OTA or recovery ZIP,\n"
		   "an Odin .tar.md5, a factory .tgz or a block OTA's system.new.dat[.br]) into\n"
		   "the new Guest Bundle directory BUNDLE, and print its bundle.json path.\n"
		   "Exit status: 0 imported, 2 usage, 10 + the error kind otherwise.\n",
		stderr);
	return 2;
}

} // namespace

int main(int argc, char **argv)
{
	firmarium::ImportOptions options;
	bool quiet = false;
	std::string firmware, bundle;
	for (int i = 1; i < argc; ++i) {
		const std::string_view a = argv[i];
		if (a == "--transfer-list" && i + 1 < argc) {
			options.transferList = argv[++i];
		} else if (a == "--reserve-mib" && i + 1 < argc) {
			options.reserveBytes = std::strtoull(argv[++i], nullptr, 10) << 20;
		} else if (a == "--quiet") {
			quiet = true;
		} else if (a == "-h" || a == "--help") {
			usage();
			return 0;
		} else if (!a.empty() && a[0] == '-') {
			return usage();
		} else if (firmware.empty()) {
			firmware = a;
		} else if (bundle.empty()) {
			bundle = a;
		} else {
			return usage();
		}
	}
	if (firmware.empty() || bundle.empty())
		return usage();
	if (!quiet)
		options.log = [](std::string_view line) {
			std::fprintf(stderr, "firmarium-import: %.*s\n", static_cast<int>(line.size()), line.data());
		};
	try {
		const auto manifest = firmarium::importFirmware(firmware, bundle, options);
		std::printf("%s\n", manifest.c_str());
		return 0;
	} catch (const firmarium::ImportError &error) {
		std::fprintf(stderr, "firmarium-import: %s: %s\n", std::string(firmarium::errorKindName(error.kind())).c_str(),
			error.what());
		return 10 + static_cast<int>(error.kind());
	} catch (const std::exception &error) {
		std::fprintf(stderr, "firmarium-import: %s\n", error.what());
		return 1;
	}
}
