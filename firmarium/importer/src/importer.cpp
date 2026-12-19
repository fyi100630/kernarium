// SPDX-License-Identifier: GPL-2.0-or-later
// The import pipeline: unwrap containers and compression until partition
// images remain, place the wanted ones in the bundle, then read their build
// properties and init rc files and write bundle.json.
#include "firmarium/importer.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <system_error>

#include "analyze.hpp"
#include "archive.hpp"
#include "bytes.hpp"
#include "codec.hpp"
#include "fs.hpp"
#include "images.hpp"
#include "io.hpp"
#include "json.hpp"
#include "sha256.hpp"

namespace firmarium {

namespace {

namespace fsys = std::filesystem;

// Partitions a guest can use; anything else is recorded as skipped.
const std::set<std::string> wantedPartitions = {
	"system", "system_ext", "product", "vendor", "odm", "vendor_dlkm", "odm_dlkm", "system_dlkm",
	"boot", "init_boot", "vendor_boot", "recovery",
};

std::string lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return s;
}

bool endsWith(const std::string &s, const std::string &suffix)
{
	return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// "IMAGES/system.img.ext4.lz4" -> "system"; "system_a.img" -> "system"
// with slot "a".
std::string partitionName(const std::string &path, std::string *slot = nullptr)
{
	std::string name = lower(path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1));
	for (bool changed = true; changed;) {
		changed = false;
		for (const char *ext : {".lz4", ".gz", ".xz", ".bz2", ".zst", ".br", ".img", ".ext4", ".erofs", ".raw",
			     ".sparse", ".simg", ".bin", ".dat", ".new"}) {
			if (endsWith(name, ext) && name.size() > std::strlen(ext)) {
				name.resize(name.size() - std::strlen(ext));
				changed = true;
			}
		}
	}
	if (endsWith(name, "_a") || endsWith(name, "_b")) {
		if (slot)
			*slot = name.substr(name.size() - 1);
		name.resize(name.size() - 2);
	}
	return name;
}

class Importer {
public:
	Importer(const fsys::path &bundle, const ImportOptions &options) : bundle_(bundle), options_(options)
	{
		std::error_code ec;
		if (fsys::exists(bundle, ec))
			fail(ErrorKind::io, "the bundle directory already exists: " + bundle.filename().string());
		fsys::create_directories(bundle / "partitions", ec);
		if (ec)
			fail(ErrorKind::io, "cannot create the bundle directory: " + ec.message());
		work_ = options.scratchDirectory.empty() ? bundle / ".work" : options.scratchDirectory / ".firmarium-work";
		fsys::create_directories(work_, ec);
		if (ec)
			fail(ErrorKind::io, "cannot create the scratch directory: " + ec.message());
	}

	~Importer()
	{
		std::error_code ec;
		fsys::remove_all(work_, ec);
	}
	Importer(const Importer &) = delete;
	Importer &operator=(const Importer &) = delete;

	fsys::path run(const fsys::path &firmware)
	{
		const std::string name = firmware.filename().string();
		chain_.push_back(name);
		if (!options_.transferList.empty() || endsWith(lower(name), ".new.dat") || endsWith(lower(name), ".new.dat.br")) {
			importBlockOta(firmware, name);
		} else {
			FileReader reader(firmware);
			classify(reader, name, 0, false);
		}
		if (!placed_.count("system"))
			fail(ErrorKind::notFound, "no Android system partition was found in " + name);
		return writeManifest(name, fsys::file_size(firmware));
	}

private:
	void note(const std::string &line)
	{
		if (options_.log)
			options_.log(line);
	}

	fsys::path temp(const std::string &hint)
	{
		return work_ / (std::to_string(++tempCounter_) + "-" + partitionName(hint));
	}

	void recordFormat(const std::string &format)
	{
		if (std::find(formats_.begin(), formats_.end(), format) == formats_.end())
			formats_.push_back(format);
	}

	// Write a stream to a scratch file, then classify that file.
	void classifyStream(Stream &in, const std::string &name, int depth)
	{
		const fsys::path path = temp(name);
		{
			FileWriter w(path, options_.reserveBytes);
			copyStream(in, w);
			w.finish(w.position());
		}
		classifyFile(path, name, depth);
	}

	void classifyFile(const fsys::path &path, const std::string &name, int depth)
	{
		bool placedHere = false;
		{
			FileReader reader(path);
			placedHere = classify(reader, name, depth, true, &path);
		}
		std::error_code ec;
		if (!placedHere)
			fsys::remove(path, ec);
	}

	// Returns true when the file itself was moved into the bundle.
	bool classify(const Reader &reader, const std::string &name, int depth, bool scratch,
		const fsys::path *scratchPath = nullptr)
	{
		if (depth > 8)
			fail(ErrorKind::unsupported, name + ": containers nested too deeply");
		std::vector<std::byte> head(static_cast<std::size_t>(std::min<std::uint64_t>(reader.size(), 8192)));
		reader.readAt(0, head);
		const Compression compression = detectCompression(head);
		if (compression != Compression::none) {
			recordFormat(std::string(compressionName(compression)));
			ReaderStream raw(reader);
			std::unique_ptr<Stream> decoded = decompress(compression, raw);
			classifyMaybeTar(*decoded, stripCompressionExtension(name), depth + 1);
			return false;
		}
		if (isZip(reader)) {
			recordFormat("zip");
			importZip(reader, depth);
			return false;
		}
		if (isTar(head)) {
			recordFormat("tar");
			ReaderStream raw(reader);
			importTar(raw, depth);
			return false;
		}
		if (isPayload(reader)) {
			recordFormat("payload");
			importPayload(reader);
			return false;
		}
		if (isSparseImage(reader)) {
			recordFormat("sparse");
			const fsys::path out = temp(name);
			unsparse(reader, out, options_.reserveBytes);
			classifyFile(out, name, depth + 1);
			return false;
		}
		if (isSuperImage(reader)) {
			recordFormat("super");
			importSuper(reader, depth);
			return false;
		}
		std::string slot;
		std::string partition = partitionName(name, &slot);
		if (!wantedPartitions.count(partition)) {
			// A GSI ships as one image named after the build
			// ("Evox-12.4-GSI_treble_arm64-ab-...img.xz"): an image of
			// another name whose files are an Android system is the system,
			// when nothing else is.
			if (placed_.count("system") || !holdsSystem(reader)) {
				skipped_.insert(partition);
				return false;
			}
			note(name + " holds an Android system");
			partition = "system";
			slot.clear();
		}
		if (slot == "b" && placed_.count(partition))
			return false;
		std::string filesystem = "none";
		if (isBootImage(reader)) {
			filesystem = "boot-image";
		} else if (auto fs = openFileSystem(reader)) {
			filesystem = fs->type();
			recordFormat(filesystem);
		}
		place(reader, partition, filesystem, scratch ? scratchPath : nullptr);
		return scratch;
	}

	static std::string stripCompressionExtension(const std::string &name)
	{
		const std::string l = lower(name);
		for (const char *ext : {".lz4", ".gz", ".tgz", ".xz", ".bz2", ".zst"})
			if (endsWith(l, ext))
				return name.substr(0, name.size() - std::strlen(ext)) + (std::strcmp(ext, ".tgz") == 0 ? ".tar" : "");
		return name;
	}

	// A decompressed stream is either a tar (a factory .tgz) or an image.
	void classifyMaybeTar(Stream &in, const std::string &name, int depth)
	{
		std::array<std::byte, 512> first {};
		std::size_t got = 0;
		while (got < first.size()) {
			const std::size_t n = in.read(std::span(first).subspan(got));
			if (n == 0)
				break;
			got += n;
		}
		class Prefixed final : public Stream {
		public:
			Prefixed(std::span<const std::byte> prefix, Stream &rest) : prefix_(prefix), rest_(rest) {}
			std::size_t read(std::span<std::byte> out) override
			{
				if (at_ < prefix_.size()) {
					const std::size_t take = std::min(out.size(), prefix_.size() - at_);
					std::memcpy(out.data(), prefix_.data() + at_, take);
					at_ += take;
					return take;
				}
				return rest_.read(out);
			}

		private:
			std::span<const std::byte> prefix_;
			Stream &rest_;
			std::size_t at_ = 0;
		};
		Prefixed whole {std::span<const std::byte>(first).first(got), in};
		if (got == first.size() && isTar(first)) {
			recordFormat("tar");
			importTar(whole, depth);
		} else {
			classifyStream(whole, name, depth);
		}
	}

	void importZip(const Reader &zip, int depth)
	{
		const std::vector<ZipEntry> entries = readZipDirectory(zip);
		auto find = [&](const std::string &n) -> const ZipEntry * {
			for (const ZipEntry &e : entries)
				if (e.name == n)
					return &e;
			return nullptr;
		};
		if (const ZipEntry *payload = find("payload.bin")) {
			if (payload->method != 0)
				fail(ErrorKind::unsupported, "payload.bin is compressed inside the ZIP");
			const std::uint64_t data = zipDataOffset(zip, *payload);
			SliceReader slice(zip, data, payload->size, "payload.bin");
			recordFormat("payload");
			importPayload(slice);
			return;
		}
		bool blockOta = false;
		for (const ZipEntry &e : entries) {
			const std::string n = e.name;
			if (!endsWith(n, ".transfer.list") || n.find('/') != std::string::npos)
				continue;
			const std::string prefix = n.substr(0, n.size() - std::strlen(".transfer.list"));
			const ZipEntry *data = find(prefix + ".new.dat.br");
			const bool brotli = data != nullptr;
			if (!data)
				data = find(prefix + ".new.dat");
			if (!data)
				continue;
			blockOta = true;
			recordFormat(brotli ? "ota-dat-br" : "ota-dat");
			std::string list;
			{
				auto s = openZipEntry(zip, e);
				std::vector<std::byte> buf(static_cast<std::size_t>(e.size));
				s->readExact(buf, "transfer list");
				list.assign(bytes::asText(buf));
			}
			auto raw = openZipEntry(zip, *data);
			std::unique_ptr<Stream> decoded;
			if (brotli)
				decoded = decompress(Compression::brotli, *raw);
			const fsys::path out = temp(prefix);
			applyTransferList(list, decoded ? *decoded : *raw, out, options_.reserveBytes);
			classifyFile(out, prefix + ".img", depth + 1);
		}
		if (blockOta)
			return;
		for (const ZipEntry &e : entries) {
			if (endsWith(e.name, "/"))
				continue;
			const std::string l = lower(e.name);
			const bool nestedZip = endsWith(l, ".zip");
			const bool image = endsWith(l, ".img") || endsWith(l, ".img.lz4") || endsWith(l, ".img.gz") ||
				endsWith(l, ".img.xz") || endsWith(l, ".img.ext4") || endsWith(l, ".tar") || endsWith(l, ".tar.md5");
			if (!nestedZip && !image)
				continue;
			if (!nestedZip && !endsWith(l, ".tar") && !endsWith(l, ".tar.md5")) {
				std::string slot;
				const std::string p = partitionName(e.name, &slot);
				if (!wantedPartitions.count(p) && p != "super") {
					skipped_.insert(p);
					continue;
				}
			}
			note("unpacking " + e.name);
			auto s = openZipEntry(zip, e);
			classifyStream(*s, e.name, depth + 1);
		}
	}

	std::uint64_t zipDataOffset(const Reader &zip, const ZipEntry &e)
	{
		const std::vector<std::byte> h = zip.read(e.localHeader, 30);
		return e.localHeader + 30 + bytes::le16(h, 26) + bytes::le16(h, 28);
	}

	void importTar(Stream &tar, int depth)
	{
		walkTar(tar, [&](const TarEntry &e, Stream &body) {
			if (!e.regular)
				return;
			const std::string l = lower(e.name);
			const bool nested = endsWith(l, ".zip") || endsWith(l, ".tar") || endsWith(l, ".tar.md5");
			if (!nested) {
				std::string slot;
				const std::string p = partitionName(e.name, &slot);
				if (!wantedPartitions.count(p) && p != "super") {
					skipped_.insert(p);
					return;
				}
			}
			note("unpacking " + e.name);
			classifyStream(body, e.name, depth + 1);
		});
	}

	void importPayload(const Reader &payload)
	{
		for (const PayloadPartition &p : readPayloadPartitions(payload))
			if (!wantedPartitions.count(p.name))
				skipped_.insert(p.name);
		std::map<std::string, fsys::path> outputs;
		extractPayload(
			payload, [&](const std::string &n) { return wantedPartitions.count(n) > 0; },
			[&](const std::string &n) {
				note("extracting " + n + " from payload.bin");
				return outputs[n] = temp(n);
			},
			options_.reserveBytes);
		for (const auto &[n, path] : outputs)
			classifyFile(path, n + ".img", 1);
	}

	void importSuper(const Reader &super, int depth)
	{
		std::vector<LogicalPartition> parts = readSuperPartitions(super);
		for (const LogicalPartition &p : parts) {
			std::string slot;
			const std::string n = partitionName(p.name, &slot);
			if (!wantedPartitions.count(n)) {
				skipped_.insert(n);
				continue;
			}
			if (p.size == 0 || slot == "b")
				continue; // the other slot of an A/B super is empty
			note("extracting " + p.name + " from super");
			const fsys::path out = temp(p.name);
			extractLogicalPartition(super, p, out, options_.reserveBytes);
			classifyFile(out, n + ".img", depth + 1);
		}
	}

	void importBlockOta(const fsys::path &data, const std::string &name)
	{
		if (options_.transferList.empty())
			fail(ErrorKind::notFound, name + ": a block OTA needs its .transfer.list (--transfer-list)");
		FileReader listReader(options_.transferList);
		const std::vector<std::byte> list = listReader.read(0, static_cast<std::size_t>(listReader.size()));
		FileReader dataReader(data);
		ReaderStream raw(dataReader);
		std::unique_ptr<Stream> decoded;
		if (endsWith(lower(name), ".br")) {
			decoded = decompress(Compression::brotli, raw);
			recordFormat("ota-dat-br");
		} else {
			recordFormat("ota-dat");
		}
		std::string prefix = name.substr(0, name.find(".new.dat"));
		const fsys::path out = temp(prefix);
		applyTransferList(std::string(bytes::asText(list)), decoded ? *decoded : raw, out, options_.reserveBytes);
		classifyFile(out, prefix + ".img", 1);
	}

	// Whether READER is a file system with an Android system's files: a
	// system-as-root image's /system/build.prop, or an older system's
	// /build.prop beside /framework.
	static bool holdsSystem(const Reader &reader)
	{
		try {
			const std::unique_ptr<FileSystem> fs = openFileSystem(reader);
			if (!fs)
				return false;
			if (fs->resolve("/system/build.prop") && fs->resolve("/system/framework"))
				return true;
			return fs->resolve("/build.prop") && fs->resolve("/framework");
		} catch (const ImportError &) {
			return false;
		}
	}

	void place(const Reader &reader, const std::string &partition, const std::string &filesystem,
		const fsys::path *scratchPath)
	{
		const fsys::path target = bundle_ / "partitions" / (partition + ".img");
		std::error_code ec;
		fsys::remove(target, ec);
		if (scratchPath) {
			fsys::rename(*scratchPath, target, ec);
			if (ec)
				fail(ErrorKind::io, "cannot move " + partition + " into the bundle: " + ec.message());
		} else {
			FileWriter w(target, options_.reserveBytes);
			ReaderStream s(reader);
			copyStream(s, w);
			w.finish(reader.size());
		}
		placed_[partition] = filesystem;
		note("placed " + partition + " (" + filesystem + ")");
	}

	void readProps(const FileSystem &fs, std::initializer_list<const char *> paths, Properties &into)
	{
		for (const char *p : paths)
			if (auto data = fs.readFile(p))
				parseBuildProp(bytes::asText(*data), into);
	}

	void readRcDirectory(const FileSystem &fs, const std::string &dir, const std::string &label, InitRc &rc)
	{
		std::vector<std::string> names = fs.listDirectory(dir);
		std::sort(names.begin(), names.end());
		for (const std::string &n : names)
			if (endsWith(n, ".rc"))
				if (auto data = fs.readFile(dir + "/" + n))
					parseInitRc(bytes::asText(*data), label + dir + "/" + n, rc);
	}

	fsys::path writeManifest(const std::string &sourceName, std::uint64_t sourceSize)
	{
		Properties systemProps, vendorProps;
		InitRc rc;
		bool systemAsRoot = false;
		json::Array partitions;
		std::vector<std::string> notes;
		for (const auto &[name, filesystem] : placed_) {
			const fsys::path path = bundle_ / "partitions" / (name + ".img");
			FileReader reader(path);
			Sha256 sha;
			{
				ReaderStream s(reader);
				std::vector<std::byte> buf(1 << 20);
				for (std::size_t n; (n = s.read(buf)) > 0;)
					sha.update(std::span(buf).first(n));
			}
			partitions.push_back(json::Object {
				{"name", name},
				{"file", "partitions/" + name + ".img"},
				{"bytes", reader.size()},
				{"sha256", sha.hexFinish()},
				{"filesystem", filesystem},
			});
			try {
				if (filesystem == "boot-image") {
					std::vector<std::byte> ramdisk = bootImageRamdisk(reader);
					if (!ramdisk.empty())
						readRamdisk(ramdisk, name, rc);
					continue;
				}
				const std::unique_ptr<FileSystem> fs = openFileSystem(reader);
				if (!fs)
					continue;
				if (name == "system") {
					systemAsRoot = fs->resolve("/system/build.prop").has_value();
					if (systemAsRoot)
						json::set(*json::object(partitions.back()), "carries", carriedPartitions(*fs));
					readProps(*fs, {"/system/build.prop", "/build.prop"}, systemProps);
					readRcDirectory(*fs, systemAsRoot ? "/system/etc/init" : "/etc/init", "system:", rc);
					if (systemAsRoot) {
						for (const char *p : {"/system/etc/init/hw/init.rc", "/init.rc"})
							if (auto data = fs->readFile(p))
								parseInitRc(bytes::asText(*data), std::string("system:") + p, rc);
					}
				} else if (name == "system_ext" || name == "product") {
					readProps(*fs, {"/etc/build.prop", "/build.prop"}, systemProps);
					readRcDirectory(*fs, "/etc/init", name + ":", rc);
				} else if (name == "vendor" || name == "odm") {
					readProps(*fs, {"/build.prop", "/etc/build.prop"}, vendorProps);
					readRcDirectory(*fs, "/etc/init", name + ":", rc);
				}
			} catch (const ImportError &error) {
				notes.push_back(name + ": " + error.what());
				note("cannot read " + name + ": " + error.what());
			}
		}
		const Summary s = summarize(systemProps, vendorProps, systemAsRoot);
		json::Array services;
		for (const InitService &svc : rc.services) {
			json::Array argv, classes;
			for (const std::string &a : svc.argv)
				argv.push_back(a);
			for (const std::string &c : svc.classes)
				classes.push_back(c);
			services.push_back(json::Object {
				{"name", svc.name},
				{"argv", argv},
				{"classes", classes},
				{"user", svc.user},
				{"oneshot", svc.oneshot},
				{"disabled", svc.disabled},
				{"source", svc.source},
			});
		}
		json::Array triggers, abis, reasons, formats, skipped, noteValues;
		for (const std::string &t : rc.triggers)
			triggers.push_back(t);
		for (const std::string &a : s.abis)
			abis.push_back(a);
		for (const std::string &r : s.reasons)
			reasons.push_back(r);
		for (const std::string &f : formats_)
			formats.push_back(f);
		for (const std::string &k : skipped_)
			if (!placed_.count(k))
				skipped.push_back(k);
		for (const std::string &n : notes)
			noteValues.push_back(n);
		const json::Object manifest {
			{"schema", 1},
			{"source", json::Object {{"name", sourceName}, {"bytes", sourceSize}, {"formats", formats}}},
			{"android", json::Object {
				{"release", s.release},
				{"sdk", s.sdk},
				{"fingerprint", s.fingerprint},
				{"brand", s.brand},
				{"manufacturer", s.manufacturer},
				{"model", s.model},
				{"device", s.device},
				{"security_patch", s.securityPatch},
				{"abis", abis},
				{"treble", s.treble},
				{"dynamic_partitions", s.dynamicPartitions},
				{"system_as_root", s.systemAsRoot},
			}},
			{"path", json::Object {{"suggested", s.suggestedPath}, {"reasons", reasons}}},
			{"partitions", partitions},
			{"skipped_partitions", skipped},
			{"start_plan", json::Object {{"services", services}, {"triggers", triggers}}},
			{"notes", noteValues},
		};
		const fsys::path manifestPath = bundle_ / "bundle.json";
		const std::string text = json::dump(manifest);
		FileWriter w(manifestPath, 0);
		w.write(std::as_bytes(std::span(text.data(), text.size())));
		w.finish(text.size());
		return manifestPath;
	}

	// The partitions a system-as-root image carries inside itself: a GSI's
	// /system/system_ext and /system/product are directories with files
	// (its /system_ext and /product link to them), where a system built for
	// separate partitions has links there instead.
	static json::Array carriedPartitions(const FileSystem &fs)
	{
		json::Array carried;
		const auto system = fs.resolve("/system");
		if (!system)
			return carried;
		const auto entries = fs.list(*system);
		for (const char *name : {"system_ext", "product"}) {
			for (const DirEntry &entry : entries) {
				if (entry.name != name)
					continue;
				if (fs.info(entry.node).type != NodeType::directory)
					break;
				for (const DirEntry &child : fs.list(entry.node))
					if (child.name != "." && child.name != "..") {
						carried.push_back(std::string(name));
						break;
					}
				break;
			}
		}
		return carried;
	}

	void readRamdisk(std::vector<std::byte> &ramdisk, const std::string &partition, InitRc &rc)
	{
		std::vector<std::byte> cpio;
		const Compression c = detectCompression(ramdisk);
		if (c == Compression::none) {
			cpio = std::move(ramdisk);
		} else {
			MemoryReader mem(std::move(ramdisk), partition + " ramdisk");
			ReaderStream raw(mem);
			std::unique_ptr<Stream> d = decompress(c, raw);
			std::vector<std::byte> buf(1 << 16);
			for (std::size_t n; (n = d->read(buf)) > 0;) {
				cpio.insert(cpio.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
				if (cpio.size() > (256u << 20))
					fail(ErrorKind::unsupported, partition + ": ramdisk larger than 256 MiB");
			}
		}
		const auto files = readCpio(cpio, [](const std::string &n) {
			return endsWith(n, ".rc") && n.find('/') == std::string::npos;
		});
		for (const auto &[n, data] : files)
			parseInitRc(bytes::asText(data), partition + ":/" + n, rc);
	}

	fsys::path bundle_;
	ImportOptions options_;
	fsys::path work_;
	int tempCounter_ = 0;
	std::vector<std::string> chain_;
	std::vector<std::string> formats_;
	std::map<std::string, std::string> placed_;
	std::set<std::string> skipped_;
};

} // namespace

fsys::path importFirmware(const fsys::path &firmware, const fsys::path &bundle, const ImportOptions &options)
{
	std::error_code ec;
	const bool existed = fsys::exists(bundle, ec);
	try {
		Importer importer(bundle, options);
		return importer.run(firmware);
	} catch (...) {
		// A failed import leaves no partial bundle behind.
		if (!existed)
			fsys::remove_all(bundle, ec);
		throw;
	}
}

} // namespace firmarium
