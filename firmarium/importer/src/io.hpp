// SPDX-License-Identifier: GPL-2.0-or-later
// Random-access readers, sequential streams and space-checked file writers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "firmarium/importer.hpp"

namespace firmarium {

[[noreturn]] void fail(ErrorKind kind, const std::string &message);

// A random-access byte source. readAt throws `truncated` past the end.
class Reader {
public:
	virtual ~Reader() = default;
	[[nodiscard]] virtual std::uint64_t size() const = 0;
	virtual void readAt(std::uint64_t offset, std::span<std::byte> out) const = 0;
	[[nodiscard]] std::vector<std::byte> read(std::uint64_t offset, std::size_t length) const;
	[[nodiscard]] virtual std::string name() const = 0;
};

class FileReader final : public Reader {
public:
	explicit FileReader(const std::filesystem::path &path);
	~FileReader() override;
	FileReader(const FileReader &) = delete;
	FileReader &operator=(const FileReader &) = delete;
	[[nodiscard]] std::uint64_t size() const override { return size_; }
	void readAt(std::uint64_t offset, std::span<std::byte> out) const override;
	[[nodiscard]] std::string name() const override { return path_.filename().string(); }

private:
	std::filesystem::path path_;
	int fd_ = -1;
	std::uint64_t size_ = 0;
};

class MemoryReader final : public Reader {
public:
	explicit MemoryReader(std::vector<std::byte> data, std::string name = "memory")
		: data_(std::move(data)), name_(std::move(name))
	{
	}
	[[nodiscard]] std::uint64_t size() const override { return data_.size(); }
	void readAt(std::uint64_t offset, std::span<std::byte> out) const override;
	[[nodiscard]] std::string name() const override { return name_; }

private:
	std::vector<std::byte> data_;
	std::string name_;
};

// A window [offset, offset + length) of another reader.
class SliceReader final : public Reader {
public:
	SliceReader(const Reader &base, std::uint64_t offset, std::uint64_t length, std::string name);
	[[nodiscard]] std::uint64_t size() const override { return length_; }
	void readAt(std::uint64_t offset, std::span<std::byte> out) const override;
	[[nodiscard]] std::string name() const override { return name_; }

private:
	const Reader &base_;
	std::uint64_t offset_;
	std::uint64_t length_;
	std::string name_;
};

// A sequential byte source. read returns 0 only at the end.
class Stream {
public:
	virtual ~Stream() = default;
	virtual std::size_t read(std::span<std::byte> out) = 0;
	// Fill OUT completely or throw `truncated`.
	void readExact(std::span<std::byte> out, const char *what);
	// Discard COUNT bytes or throw `truncated`.
	void skip(std::uint64_t count, const char *what);
};

class ReaderStream final : public Stream {
public:
	ReaderStream(const Reader &reader, std::uint64_t offset, std::uint64_t length)
		: reader_(reader), position_(offset), end_(offset + length)
	{
	}
	explicit ReaderStream(const Reader &reader) : ReaderStream(reader, 0, reader.size()) {}
	std::size_t read(std::span<std::byte> out) override;

private:
	const Reader &reader_;
	std::uint64_t position_;
	std::uint64_t end_;
};

// At most LIMIT bytes of another stream.
class LimitedStream final : public Stream {
public:
	LimitedStream(Stream &base, std::uint64_t limit) : base_(base), remaining_(limit) {}
	std::size_t read(std::span<std::byte> out) override;
	[[nodiscard]] std::uint64_t remaining() const { return remaining_; }

private:
	Stream &base_;
	std::uint64_t remaining_;
};

// Writes a file, refusing to grow it past the volume's free space minus the
// reserve. Holes are written sparsely where the host supports it.
class FileWriter {
public:
	FileWriter(const std::filesystem::path &path, std::uint64_t reserveBytes);
	~FileWriter();
	FileWriter(const FileWriter &) = delete;
	FileWriter &operator=(const FileWriter &) = delete;
	void write(std::span<const std::byte> data);
	void writeAt(std::uint64_t offset, std::span<const std::byte> data);
	// Extend with zeros (a hole) to OFFSET + LENGTH.
	void zeroAt(std::uint64_t offset, std::uint64_t length);
	void finish(std::uint64_t finalSize);
	[[nodiscard]] std::uint64_t position() const { return position_; }
	[[nodiscard]] const std::filesystem::path &path() const { return path_; }

private:
	void reserve(std::uint64_t bytes);
	std::filesystem::path path_;
	int fd_ = -1;
	std::uint64_t position_ = 0;
	std::uint64_t written_ = 0;
	std::uint64_t budget_ = 0;
	std::uint64_t reserveBytes_;
};

// Copy a whole stream into a writer; returns the byte count.
std::uint64_t copyStream(Stream &in, FileWriter &out);

} // namespace firmarium
