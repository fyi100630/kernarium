// SPDX-License-Identifier: GPL-2.0-or-later
#include "io.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace firmarium {

std::string_view errorKindName(ErrorKind kind) noexcept
{
	switch (kind) {
	case ErrorKind::io: return "io";
	case ErrorKind::truncated: return "truncated";
	case ErrorKind::badMagic: return "bad-magic";
	case ErrorKind::corrupt: return "corrupt";
	case ErrorKind::unsupported: return "unsupported";
	case ErrorKind::noSpace: return "no-space";
	case ErrorKind::notFound: return "not-found";
	}
	return "unknown";
}

void fail(ErrorKind kind, const std::string &message)
{
	throw ImportError(kind, message);
}

static std::string systemError(const std::string &what)
{
	return what + ": " + std::strerror(errno);
}

std::vector<std::byte> Reader::read(std::uint64_t offset, std::size_t length) const
{
	std::vector<std::byte> out(length);
	readAt(offset, out);
	return out;
}

FileReader::FileReader(const std::filesystem::path &path) : path_(path)
{
	fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (fd_ < 0)
		fail(ErrorKind::io, systemError("cannot open " + path.filename().string()));
	struct stat st {};
	if (::fstat(fd_, &st) != 0) {
		::close(fd_);
		fail(ErrorKind::io, systemError("cannot stat " + path.filename().string()));
	}
	size_ = static_cast<std::uint64_t>(st.st_size);
}

FileReader::~FileReader()
{
	if (fd_ >= 0)
		::close(fd_);
}

void FileReader::readAt(std::uint64_t offset, std::span<std::byte> out) const
{
	if (offset > size_ || out.size() > size_ - offset)
		fail(ErrorKind::truncated, name() + ": read past the end at offset " + std::to_string(offset));
	std::size_t done = 0;
	while (done < out.size()) {
		const ssize_t got = ::pread(fd_, out.data() + done, out.size() - done,
			static_cast<off_t>(offset + done));
		if (got < 0) {
			if (errno == EINTR)
				continue;
			fail(ErrorKind::io, systemError("cannot read " + name()));
		}
		if (got == 0)
			fail(ErrorKind::truncated, name() + ": file shrank while reading");
		done += static_cast<std::size_t>(got);
	}
}

void MemoryReader::readAt(std::uint64_t offset, std::span<std::byte> out) const
{
	if (offset > data_.size() || out.size() > data_.size() - offset)
		fail(ErrorKind::truncated, name_ + ": read past the end at offset " + std::to_string(offset));
	std::copy_n(data_.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
}

SliceReader::SliceReader(const Reader &base, std::uint64_t offset, std::uint64_t length, std::string name)
	: base_(base), offset_(offset), length_(length), name_(std::move(name))
{
	if (offset > base.size() || length > base.size() - offset)
		fail(ErrorKind::truncated, name_ + ": extends past the end of " + base.name());
}

void SliceReader::readAt(std::uint64_t offset, std::span<std::byte> out) const
{
	if (offset > length_ || out.size() > length_ - offset)
		fail(ErrorKind::truncated, name_ + ": read past the end at offset " + std::to_string(offset));
	base_.readAt(offset_ + offset, out);
}

void Stream::readExact(std::span<std::byte> out, const char *what)
{
	std::size_t done = 0;
	while (done < out.size()) {
		const std::size_t got = read(out.subspan(done));
		if (got == 0)
			fail(ErrorKind::truncated, std::string(what) + ": stream ends early");
		done += got;
	}
}

void Stream::skip(std::uint64_t count, const char *what)
{
	std::array<std::byte, 65536> buffer {};
	while (count > 0) {
		const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(count, buffer.size()));
		const std::size_t got = read(std::span(buffer).first(want));
		if (got == 0)
			fail(ErrorKind::truncated, std::string(what) + ": stream ends early");
		count -= got;
	}
}

std::size_t ReaderStream::read(std::span<std::byte> out)
{
	const std::uint64_t left = end_ - position_;
	const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(left, out.size()));
	if (take == 0)
		return 0;
	reader_.readAt(position_, out.first(take));
	position_ += take;
	return take;
}

std::size_t LimitedStream::read(std::span<std::byte> out)
{
	const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(remaining_, out.size()));
	if (want == 0)
		return 0;
	const std::size_t got = base_.read(out.first(want));
	remaining_ -= got;
	return got;
}

FileWriter::FileWriter(const std::filesystem::path &path, std::uint64_t reserveBytes)
	: path_(path), reserveBytes_(reserveBytes)
{
	fd_ = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (fd_ < 0)
		fail(ErrorKind::io, systemError("cannot create " + path.filename().string()));
}

FileWriter::~FileWriter()
{
	if (fd_ >= 0)
		::close(fd_);
}

void FileWriter::reserve(std::uint64_t bytes)
{
	// Budget the bytes actually written (holes take no space): ask the
	// volume for at most 64 MiB of headroom at a time, so a stream of small
	// writes costs one statvfs per step.
	if (written_ + bytes <= budget_) {
		written_ += bytes;
		return;
	}
	struct statvfs vfs {};
	if (::fstatvfs(fd_, &vfs) != 0)
		fail(ErrorKind::io, systemError("cannot read free space for " + path_.filename().string()));
	const std::uint64_t freeBytes = static_cast<std::uint64_t>(vfs.f_bavail) * vfs.f_frsize;
	const std::uint64_t available = freeBytes > reserveBytes_ ? freeBytes - reserveBytes_ : 0;
	if (bytes > available)
		fail(ErrorKind::noSpace, "not enough free space to write " + path_.filename().string() + ": " +
				std::to_string(bytes) + " more bytes needed, " + std::to_string(available) +
				" available above the reserve");
	written_ += bytes;
	budget_ = written_ + std::min<std::uint64_t>(available - bytes, 64ull << 20);
}

void FileWriter::writeAt(std::uint64_t offset, std::span<const std::byte> data)
{
	reserve(data.size());
	std::size_t done = 0;
	while (done < data.size()) {
		const ssize_t put = ::pwrite(fd_, data.data() + done, data.size() - done,
			static_cast<off_t>(offset + done));
		if (put < 0) {
			if (errno == EINTR)
				continue;
			if (errno == ENOSPC)
				fail(ErrorKind::noSpace, "the volume filled while writing " + path_.filename().string());
			fail(ErrorKind::io, systemError("cannot write " + path_.filename().string()));
		}
		done += static_cast<std::size_t>(put);
	}
	position_ = std::max(position_, offset + data.size());
}

void FileWriter::write(std::span<const std::byte> data)
{
	writeAt(position_, data);
}

void FileWriter::zeroAt(std::uint64_t offset, std::uint64_t length)
{
	position_ = std::max(position_, offset + length);
}

void FileWriter::finish(std::uint64_t finalSize)
{
	if (::ftruncate(fd_, static_cast<off_t>(finalSize)) != 0)
		fail(ErrorKind::io, systemError("cannot size " + path_.filename().string()));
	if (::fsync(fd_) != 0 && errno != EINVAL)
		fail(ErrorKind::io, systemError("cannot flush " + path_.filename().string()));
	position_ = finalSize;
}

std::uint64_t copyStream(Stream &in, FileWriter &out)
{
	std::vector<std::byte> buffer(1 << 20);
	std::uint64_t total = 0;
	for (;;) {
		const std::size_t got = in.read(buffer);
		if (got == 0)
			break;
		out.write(std::span(buffer).first(got));
		total += got;
	}
	return total;
}

} // namespace firmarium
