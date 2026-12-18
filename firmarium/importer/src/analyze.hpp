// SPDX-License-Identifier: GPL-2.0-or-later
// What a firmware's own files say about it: build properties and the
// services its init rc files declare.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace firmarium {

using Properties = std::map<std::string, std::string>;

// key=value lines; '#' comments, `import` lines and blank lines ignored. A
// later definition of a key wins, as in init's property loading order.
void parseBuildProp(std::string_view text, Properties &into);

struct InitService {
	std::string name;
	std::vector<std::string> argv;
	std::vector<std::string> classes;
	std::string user;
	bool oneshot = false;
	bool disabled = false;
	std::string source; // which rc file declared it
};

struct InitRc {
	std::vector<InitService> services;
	std::vector<std::string> triggers; // `on` section headers, in order
	std::vector<std::string> imports;
};

// Parse one rc file (Android init language) into SERVICES and TRIGGERS.
void parseInitRc(std::string_view text, const std::string &source, InitRc &into);

struct Summary {
	std::string release;     // ro.build.version.release
	int sdk = 0;             // ro.build.version.sdk
	std::string fingerprint;
	std::string brand, manufacturer, model, device;
	std::string securityPatch;
	std::vector<std::string> abis;
	bool treble = false;
	bool dynamicPartitions = false;
	bool systemAsRoot = false;
	std::string suggestedPath; // "T", "L", "unsupported" or "unknown"
	std::vector<std::string> reasons;
};

// Derive the summary and the suggested path from the merged properties of
// system (and system_ext/product) and vendor.
Summary summarize(const Properties &system, const Properties &vendor, bool systemAsRoot);

} // namespace firmarium
