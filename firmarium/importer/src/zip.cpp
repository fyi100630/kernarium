// SPDX-License-Identifier: GPL-2.0-or-later
// ZIP archives (PKWARE APPNOTE), including zip64; stored and deflated
// entries.
#include <algorithm>
#include <array>

#include "archive.hpp"
#include "bytes.hpp"
#include "codec.hpp"

namespace firmarium {

using namespace bytes;

bool isZip(const Reader &reader)
{
	if (reader.size() < 22)
		return false;
	std::array<std::byte, 4> m {};
	reader.readAt(0, m);
	return le32(m, 0) == 0x04034b50u || le32(m, 0) == 0x06054b50u;
}

std::vector<ZipEntry> readZipDirectory(const Reader &zip)
{
	const std::uint64_t size = zip.size();
	const std::uint64_t tail = std::min<std::uint64_t>(size, 65536 + 22);
	const std::vector<std::byte> t = zip.read(size - tail, static_cast<std::size_t>(tail));
	std::optional<std::size_t> eocd;
	for (std::size_t i = t.size() >= 22 ? t.size() - 22 + 1 : 0; i-- > 0;) {
		if (le32(t, i) == 0x06054b50u) {
			eocd = i;
			break;
		}
	}
	if (!eocd)
		fail(ErrorKind::badMagic, zip.name() + ": no ZIP end-of-directory record");
	std::uint64_t count = le16(t, *eocd + 10);
	std::uint64_t dirSize = le32(t, *eocd + 12);
	std::uint64_t dirOffset = le32(t, *eocd + 16);
	if (*eocd >= 20 && le32(t, *eocd - 20) == 0x07064b50u) {
		const std::uint64_t z64 = le64(t, *eocd - 20 + 8);
		const std::vector<std::byte> r = zip.read(z64, 56);
		if (le32(r, 0) != 0x06064b50u)
			fail(ErrorKind::corrupt, zip.name() + ": bad zip64 end-of-directory record");
		count = le64(r, 32);
		dirSize = le64(r, 40);
		dirOffset = le64(r, 48);
	}
	if (dirSize > (512u << 20))
		fail(ErrorKind::corrupt, zip.name() + ": ZIP directory too large");
	const std::vector<std::byte> d = zip.read(dirOffset, static_cast<std::size_t>(dirSize));
	std::vector<ZipEntry> entries;
	std::size_t at = 0;
	for (std::uint64_t n = 0; n < count; ++n) {
		if (at + 46 > d.size() || le32(d, at) != 0x02014b50u)
			fail(ErrorKind::corrupt, zip.name() + ": bad ZIP directory entry");
		ZipEntry e;
		const std::uint16_t flags = le16(d, at + 8);
		e.encrypted = flags & 1;
		e.method = le16(d, at + 10);
		e.compressedSize = le32(d, at + 20);
		e.size = le32(d, at + 24);
		const std::uint16_t nameLen = le16(d, at + 28);
		const std::uint16_t extraLen = le16(d, at + 30);
		const std::uint16_t commentLen = le16(d, at + 32);
		e.localHeader = le32(d, at + 42);
		if (at + 46u + nameLen + extraLen + commentLen > d.size())
			fail(ErrorKind::corrupt, zip.name() + ": ZIP directory entry runs past the directory");
		e.name = std::string(asText(std::span(d).subspan(at + 46, nameLen)));
		// The zip64 extra field holds, in order, whichever of size,
		// compressed size and offset overflowed 32 bits.
		std::size_t x = at + 46 + nameLen;
		const std::size_t xend = x + extraLen;
		while (x + 4 <= xend) {
			const std::uint16_t id = le16(d, x);
			const std::uint16_t len = le16(d, x + 2);
			if (x + 4 + len > xend)
				break;
			if (id == 0x0001) {
				std::size_t p = x + 4;
				auto take = [&](std::uint64_t &field) {
					if (field == 0xffffffffu && p + 8 <= x + 4 + len) {
						field = le64(d, p);
						p += 8;
					}
				};
				take(e.size);
				take(e.compressedSize);
				take(e.localHeader);
			}
			x += 4 + len;
		}
		entries.push_back(std::move(e));
		at += 46u + nameLen + extraLen + commentLen;
	}
	return entries;
}

namespace {

class ZipEntryStream final : public Stream {
public:
	ZipEntryStream(const Reader &zip, std::uint64_t data, const ZipEntry &e)
		: raw_(zip, data, e.compressedSize)
	{
		if (e.method == 8)
			decoded_ = decompress(Compression::deflate, raw_);
		else if (e.method == 12)
			decoded_ = decompress(Compression::bzip2, raw_);
		else if (e.method == 93)
			decoded_ = decompress(Compression::zstd, raw_);
		limited_ = std::make_unique<LimitedStream>(decoded_ ? *decoded_ : static_cast<Stream &>(raw_), e.size);
	}
	std::size_t read(std::span<std::byte> out) override { return limited_->read(out); }

private:
	ReaderStream raw_;
	std::unique_ptr<Stream> decoded_;
	std::unique_ptr<LimitedStream> limited_;
};

} // namespace

std::unique_ptr<Stream> openZipEntry(const Reader &zip, const ZipEntry &entry)
{
	if (entry.encrypted)
		fail(ErrorKind::unsupported, zip.name() + ": " + entry.name + " is encrypted");
	if (entry.method != 0 && entry.method != 8 && entry.method != 12 && entry.method != 93)
		fail(ErrorKind::unsupported, zip.name() + ": " + entry.name + " uses ZIP method " + std::to_string(entry.method));
	const std::vector<std::byte> h = zip.read(entry.localHeader, 30);
	if (le32(h, 0) != 0x04034b50u)
		fail(ErrorKind::corrupt, zip.name() + ": bad local header for " + entry.name);
	const std::uint64_t data = entry.localHeader + 30 + le16(h, 26) + le16(h, 28);
	return std::make_unique<ZipEntryStream>(zip, data, entry);
}

} // namespace firmarium
