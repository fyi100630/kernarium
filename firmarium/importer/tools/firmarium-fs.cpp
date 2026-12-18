// SPDX-License-Identifier: GPL-2.0-or-later
// firmarium-fs: list, print and verify files inside an ext4 or EROFS image
// with the importer's own readers.
#include <cstdio>
#include <string>
#include <string_view>

#include "fs.hpp"

namespace {

using namespace firmarium;

int usage()
{
	std::fputs("usage: firmarium-fs ls IMAGE [DIRECTORY]\n"
		   "       firmarium-fs cat IMAGE PATH\n"
		   "       firmarium-fs verify IMAGE\n"
		   "\n"
		   "verify reads every regular file and symbolic link and prints\n"
		   "'<type> files=N symlinks=N bytes=N', one line per file to stderr on error.\n",
		stderr);
	return 2;
}

void walk(const FileSystem &fs, std::uint64_t node, const std::string &path, std::uint64_t &files,
	std::uint64_t &links, std::uint64_t &bytes, std::uint64_t &errors, int depth)
{
	if (depth > 64)
		return;
	for (const DirEntry &e : fs.list(node)) {
		if (e.name == "." || e.name == "..")
			continue;
		const std::string p = path + "/" + e.name;
		try {
			const NodeInfo i = fs.info(e.node);
			if (i.type == NodeType::directory) {
				walk(fs, e.node, p, files, links, bytes, errors, depth + 1);
			} else if (i.type == NodeType::regular) {
				const auto data = fs.readNode(e.node, ~std::uint64_t {0});
				if (data.size() != i.size) {
					++errors;
					std::fprintf(stderr, "%s: read %zu of %llu bytes\n", p.c_str(), data.size(),
						static_cast<unsigned long long>(i.size));
				}
				bytes += data.size();
				++files;
			} else if (i.type == NodeType::symlink) {
				(void)fs.readNode(e.node, 4096);
				++links;
			}
		} catch (const ImportError &error) {
			++errors;
			std::fprintf(stderr, "%s: %s\n", p.c_str(), error.what());
		}
	}
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 3)
		return usage();
	const std::string_view command = argv[1];
	try {
		FileReader reader(argv[2]);
		const auto fs = openFileSystem(reader);
		if (!fs) {
			std::fprintf(stderr, "firmarium-fs: %s is neither ext4 nor EROFS\n", argv[2]);
			return 1;
		}
		if (command == "ls") {
			for (const std::string &name : fs->listDirectory(argc > 3 ? argv[3] : "/"))
				std::printf("%s\n", name.c_str());
			return 0;
		}
		if (command == "cat" && argc == 4) {
			const auto data = fs->readFile(argv[3], ~std::uint64_t {0});
			if (!data) {
				std::fprintf(stderr, "firmarium-fs: no regular file %s\n", argv[3]);
				return 1;
			}
			std::fwrite(data->data(), 1, data->size(), stdout);
			return 0;
		}
		if (command == "verify") {
			std::uint64_t files = 0, links = 0, bytes = 0, errors = 0;
			walk(*fs, fs->rootNode(), "", files, links, bytes, errors, 0);
			std::printf("%s files=%llu symlinks=%llu bytes=%llu\n", fs->type().c_str(),
				static_cast<unsigned long long>(files), static_cast<unsigned long long>(links),
				static_cast<unsigned long long>(bytes));
			return errors == 0 ? 0 : 1;
		}
	} catch (const ImportError &error) {
		std::fprintf(stderr, "firmarium-fs: %s\n", error.what());
		return 1;
	}
	return usage();
}
