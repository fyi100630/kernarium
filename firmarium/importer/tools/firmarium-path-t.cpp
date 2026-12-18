// SPDX-License-Identifier: GPL-2.0-or-later
// firmarium-path-t: assemble a Path T release from a Guest Bundle, as the
// application does on the device (firmarium/tools/path-t-release.py is the
// reference it is compared with).
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "firmarium/path_t.hpp"

namespace {

int usage()
{
	std::fputs("usage: firmarium-path-t --bundle DIR --base DIR --output DIR [--missing andarium|empty]\n"
		   "                        [--release-id ID] [--force] [--reserve-mib N] [--quiet]\n"
		   "\n"
		   "Write the Path T release directory --output from the Guest Bundle --bundle and\n"
		   "the installed or staged Andarium release --base, and print its path.\n"
		   "Exit status: 0 assembled, 2 usage, 10 + the error kind otherwise.\n",
		stderr);
	return 2;
}

} // namespace

int main(int argc, char **argv)
{
	firmarium::PathTOptions options;
	bool quiet = false;
	std::string bundle, base, output;
	for (int i = 1; i < argc; ++i) {
		const std::string_view a = argv[i];
		const bool value = i + 1 < argc;
		if (a == "--bundle" && value) {
			bundle = argv[++i];
		} else if (a == "--base" && value) {
			base = argv[++i];
		} else if (a == "--output" && value) {
			output = argv[++i];
		} else if (a == "--missing" && value) {
			const std::string_view m = argv[++i];
			if (m != "andarium" && m != "empty")
				return usage();
			options.emptyMissing = m == "empty";
		} else if (a == "--release-id" && value) {
			options.releaseId = argv[++i];
		} else if (a == "--reserve-mib" && value) {
			options.reserveBytes = std::strtoull(argv[++i], nullptr, 10) << 20;
		} else if (a == "--force") {
			options.force = true;
		} else if (a == "--quiet") {
			quiet = true;
		} else if (a == "-h" || a == "--help") {
			usage();
			return 0;
		} else {
			return usage();
		}
	}
	if (bundle.empty() || base.empty() || output.empty())
		return usage();
	if (!quiet)
		options.log = [](std::string_view line) {
			std::fprintf(stderr, "firmarium-path-t: %.*s\n", static_cast<int>(line.size()), line.data());
		};
	try {
		const auto result = firmarium::assemblePathT(bundle, base, output, options);
		std::printf("%s\n", result.release.c_str());
		return 0;
	} catch (const firmarium::ImportError &error) {
		std::fprintf(stderr, "firmarium-path-t: %s: %s\n", std::string(firmarium::errorKindName(error.kind())).c_str(),
			error.what());
		return 10 + static_cast<int>(error.kind());
	} catch (const std::exception &error) {
		std::fprintf(stderr, "firmarium-path-t: %s\n", error.what());
		return 1;
	}
}
