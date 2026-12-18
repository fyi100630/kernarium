// SPDX-License-Identifier: GPL-2.0-or-later
#include "analyze.hpp"

#include <algorithm>
#include <sstream>

namespace firmarium {

namespace {

std::string trim(std::string_view s)
{
	std::size_t a = 0, b = s.size();
	while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r'))
		++a;
	while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r'))
		--b;
	return std::string(s.substr(a, b - a));
}

// Split an rc line into words: whitespace separates, double quotes group,
// a backslash escapes the next character.
std::vector<std::string> words(std::string_view line)
{
	std::vector<std::string> out;
	std::string word;
	bool quoted = false, have = false;
	for (std::size_t i = 0; i < line.size(); ++i) {
		const char c = line[i];
		if (c == '\\' && i + 1 < line.size()) {
			word.push_back(line[++i]);
			have = true;
		} else if (c == '"') {
			quoted = !quoted;
			have = true;
		} else if (!quoted && (c == ' ' || c == '\t' || c == '\r')) {
			if (have)
				out.push_back(word);
			word.clear();
			have = false;
		} else if (!quoted && c == '#' && !have) {
			break;
		} else {
			word.push_back(c);
			have = true;
		}
	}
	if (have)
		out.push_back(word);
	return out;
}

std::vector<std::string> splitList(const std::string &s)
{
	std::vector<std::string> out;
	std::stringstream ss(s);
	std::string item;
	while (std::getline(ss, item, ','))
		if (!item.empty())
			out.push_back(item);
	return out;
}

std::string first(const Properties &p, std::initializer_list<const char *> keys)
{
	for (const char *k : keys)
		if (const auto it = p.find(k); it != p.end() && !it->second.empty())
			return it->second;
	return {};
}

} // namespace

void parseBuildProp(std::string_view text, Properties &into)
{
	std::size_t at = 0;
	while (at <= text.size()) {
		std::size_t end = text.find('\n', at);
		if (end == std::string_view::npos)
			end = text.size();
		const std::string line = trim(text.substr(at, end - at));
		at = end + 1;
		if (line.empty() || line[0] == '#' || line.rfind("import ", 0) == 0)
			continue;
		const std::size_t eq = line.find('=');
		if (eq == std::string::npos || eq == 0)
			continue;
		into[trim(std::string_view(line).substr(0, eq))] = trim(std::string_view(line).substr(eq + 1));
		if (end == text.size())
			break;
	}
}

void parseInitRc(std::string_view text, const std::string &source, InitRc &into)
{
	InitService *current = nullptr;
	std::string pending;
	std::size_t at = 0;
	while (at < text.size()) {
		std::size_t end = text.find('\n', at);
		if (end == std::string_view::npos)
			end = text.size();
		std::string line(text.substr(at, end - at));
		at = end + 1;
		// A trailing backslash continues the line.
		if (!line.empty() && line.back() == '\\') {
			line.pop_back();
			pending += line;
			continue;
		}
		line = pending + line;
		pending.clear();
		const std::vector<std::string> w = words(line);
		if (w.empty())
			continue;
		if (w[0] == "service" && w.size() >= 3) {
			// A later definition of a service name is ignored by init.
			const bool known = std::any_of(into.services.begin(), into.services.end(),
				[&](const InitService &s) { return s.name == w[1]; });
			if (known) {
				current = nullptr;
				continue;
			}
			InitService s;
			s.name = w[1];
			s.argv.assign(w.begin() + 2, w.end());
			s.source = source;
			into.services.push_back(std::move(s));
			current = &into.services.back();
		} else if (w[0] == "on") {
			std::string trigger;
			for (std::size_t i = 1; i < w.size(); ++i)
				trigger += (i > 1 ? " " : "") + w[i];
			into.triggers.push_back(trigger);
			current = nullptr;
		} else if (w[0] == "import" && w.size() >= 2) {
			into.imports.push_back(w[1]);
			current = nullptr;
		} else if (current) {
			if (w[0] == "class" || w[0] == "classes")
				current->classes.assign(w.begin() + 1, w.end());
			else if (w[0] == "user" && w.size() >= 2)
				current->user = w[1];
			else if (w[0] == "oneshot")
				current->oneshot = true;
			else if (w[0] == "disabled")
				current->disabled = true;
		}
	}
}

Summary summarize(const Properties &system, const Properties &vendor, bool systemAsRoot)
{
	Summary s;
	s.systemAsRoot = systemAsRoot;
	s.release = first(system, {"ro.system.build.version.release_or_codename", "ro.build.version.release_or_codename",
		"ro.system.build.version.release", "ro.build.version.release"});
	const std::string sdk = first(system, {"ro.system.build.version.sdk", "ro.build.version.sdk"});
	try {
		s.sdk = sdk.empty() ? 0 : std::stoi(sdk);
	} catch (const std::exception &) {
		s.sdk = 0;
	}
	s.fingerprint = first(system, {"ro.system.build.fingerprint", "ro.build.fingerprint"});
	s.brand = first(system, {"ro.product.system.brand", "ro.product.brand"});
	s.manufacturer = first(system, {"ro.product.system.manufacturer", "ro.product.manufacturer"});
	s.model = first(system, {"ro.product.system.model", "ro.product.model"});
	s.device = first(system, {"ro.product.system.device", "ro.product.device"});
	s.securityPatch = first(system, {"ro.build.version.security_patch"});
	std::string abis = first(system, {"ro.system.product.cpu.abilist", "ro.product.cpu.abilist"});
	if (abis.empty())
		abis = first(vendor, {"ro.vendor.product.cpu.abilist", "ro.product.cpu.abilist"});
	if (abis.empty()) {
		const std::string abi = first(system, {"ro.product.cpu.abi"});
		const std::string abi2 = first(system, {"ro.product.cpu.abi2"});
		abis = abi + (abi2.empty() ? "" : "," + abi2);
	}
	s.abis = splitList(abis);
	s.treble = first(vendor, {"ro.treble.enabled"}) == "true" || first(system, {"ro.treble.enabled"}) == "true";
	s.dynamicPartitions = first(vendor, {"ro.boot.dynamic_partitions"}) == "true" ||
		first(system, {"ro.boot.dynamic_partitions"}) == "true";

	const auto has = [&](const char *abi) { return std::find(s.abis.begin(), s.abis.end(), abi) != s.abis.end(); };
	const bool arm64 = has("arm64-v8a");
	const bool arm = arm64 || has("armeabi-v7a") || has("armeabi");
	if (s.sdk == 0 && s.abis.empty()) {
		s.suggestedPath = "unknown";
		s.reasons.push_back("no build.prop was read, so neither the Android version nor the ABIs are known");
		return s;
	}
	if (s.sdk == 0)
		s.reasons.push_back("the Android version is unknown");
	if (!arm) {
		s.suggestedPath = "unsupported";
		s.reasons.push_back("the system is not built for ARM (ABIs: " + abis + ")");
		return s;
	}
	if (s.treble && arm64 && s.sdk >= 36) {
		s.suggestedPath = "T";
		s.reasons.push_back("a Treble arm64 system of API " + std::to_string(s.sdk) +
			", close enough to the Android 17 vendor to run on it");
		if (s.sdk < 37)
			s.reasons.push_back("older than the Android 17 vendor: VINTF and sepolicy may need adapting");
		return s;
	}
	s.suggestedPath = "L";
	if (!s.treble)
		s.reasons.push_back("not a Treble system: it needs its own userspace with shims");
	else if (!arm64)
		s.reasons.push_back("a 32-bit Treble system: the Android 17 vendor is 64-bit");
	else
		s.reasons.push_back("API " + std::to_string(s.sdk) + " is too far below the Android 17 vendor");
	return s;
}

} // namespace firmarium
