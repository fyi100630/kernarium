// SPDX-License-Identifier: GPL-2.0-or-later
#include "codec.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

#if FIRMARIUM_APPLE_COMPRESSION
#include <compression.h>
#else
#include <brotli/decode.h>
#endif
#include <bzlib.h>
#include <lzma.h>
#include <zlib.h>
#if FIRMARIUM_HAVE_ZSTD
#include <zstd.h>
#endif

#include "bytes.hpp"

namespace firmarium {

std::string_view compressionName(Compression c) noexcept
{
	switch (c) {
	case Compression::none: return "none";
	case Compression::gzip: return "gzip";
	case Compression::zlib: return "zlib";
	case Compression::deflate: return "deflate";
	case Compression::xz: return "xz";
	case Compression::bzip2: return "bzip2";
	case Compression::brotli: return "brotli";
	case Compression::lz4: return "lz4";
	case Compression::zstd: return "zstd";
	}
	return "unknown";
}

Compression detectCompression(std::span<const std::byte> h) noexcept
{
	auto at = [&](std::size_t i) { return i < h.size() ? static_cast<unsigned>(h[i]) : 0x100u; };
	if (at(0) == 0x1f && at(1) == 0x8b)
		return Compression::gzip;
	if (at(0) == 0xfd && at(1) == '7' && at(2) == 'z' && at(3) == 'X' && at(4) == 'Z' && at(5) == 0)
		return Compression::xz;
	if (at(0) == 'B' && at(1) == 'Z' && at(2) == 'h' && at(3) >= '1' && at(3) <= '9')
		return Compression::bzip2;
	if (at(0) == 0x04 && at(1) == 0x22 && at(2) == 0x4d && at(3) == 0x18)
		return Compression::lz4;
	if (at(0) == 0x02 && at(1) == 0x21 && at(2) == 0x4c && at(3) == 0x18)
		return Compression::lz4; // legacy frame
	if (at(0) == 0x28 && at(1) == 0xb5 && at(2) == 0x2f && at(3) == 0xfd)
		return Compression::zstd;
	return Compression::none;
}

namespace {

constexpr std::size_t chunk = 1 << 16;

class InflateStream final : public Stream {
public:
	InflateStream(Stream &base, int windowBits) : base_(base), windowBits_(windowBits)
	{
		if (inflateInit2(&z_, windowBits_) != Z_OK)
			fail(ErrorKind::io, "zlib: cannot start a decoder");
	}
	~InflateStream() override { inflateEnd(&z_); }
	InflateStream(const InflateStream &) = delete;
	InflateStream &operator=(const InflateStream &) = delete;

	std::size_t read(std::span<std::byte> out) override
	{
		const bool gzip = windowBits_ > 15;
		std::size_t produced = 0;
		while (produced < out.size() && !done_) {
			if (z_.avail_in == 0) {
				const std::size_t got = base_.read(in_);
				if (got == 0) {
					if (ended_) {
						done_ = true;
						break;
					}
					fail(ErrorKind::truncated, "deflate: compressed stream ends early");
				}
				z_.next_in = reinterpret_cast<Bytef *>(in_.data());
				z_.avail_in = static_cast<uInt>(got);
			}
			if (ended_) {
				// Only gzip reaches here: another member follows, unless
				// what follows is padding.
				if (z_.next_in[0] != 0x1f) {
					done_ = true;
					break;
				}
				inflateReset(&z_);
				ended_ = false;
			}
			const std::size_t room = std::min<std::size_t>(out.size() - produced, 1u << 30);
			z_.next_out = reinterpret_cast<Bytef *>(out.data() + produced);
			z_.avail_out = static_cast<uInt>(room);
			const int rc = inflate(&z_, Z_NO_FLUSH);
			produced += room - z_.avail_out;
			if (rc == Z_STREAM_END) {
				ended_ = true;
				if (!gzip)
					done_ = true; // zlib and raw deflate carry one stream
				continue;
			}
			if (rc == Z_BUF_ERROR && z_.avail_in == 0)
				continue;
			if (rc != Z_OK)
				fail(ErrorKind::corrupt, std::string("deflate: ") + (z_.msg ? z_.msg : "invalid data"));
		}
		return produced;
	}

private:
	Stream &base_;
	int windowBits_;
	z_stream z_ {};
	std::array<std::byte, chunk> in_ {};
	bool ended_ = false;
	bool done_ = false;
};

class XzStream final : public Stream {
public:
	explicit XzStream(Stream &base) : base_(base)
	{
		if (lzma_auto_decoder(&s_, UINT64_MAX, LZMA_CONCATENATED) != LZMA_OK)
			fail(ErrorKind::io, "xz: cannot start a decoder");
	}
	~XzStream() override { lzma_end(&s_); }
	XzStream(const XzStream &) = delete;
	XzStream &operator=(const XzStream &) = delete;

	std::size_t read(std::span<std::byte> out) override
	{
		s_.next_out = reinterpret_cast<uint8_t *>(out.data());
		s_.avail_out = out.size();
		while (s_.avail_out > 0 && !done_) {
			lzma_action action = LZMA_RUN;
			if (s_.avail_in == 0 && !eof_) {
				const std::size_t got = base_.read(in_);
				s_.next_in = reinterpret_cast<const uint8_t *>(in_.data());
				s_.avail_in = got;
				eof_ = got == 0;
			}
			if (eof_)
				action = LZMA_FINISH;
			const lzma_ret rc = lzma_code(&s_, action);
			if (rc == LZMA_STREAM_END) {
				done_ = true;
				break;
			}
			if (rc == LZMA_BUF_ERROR && eof_)
				fail(ErrorKind::truncated, "xz: compressed stream ends early");
			if (rc != LZMA_OK)
				fail(ErrorKind::corrupt, "xz: invalid data (code " + std::to_string(static_cast<int>(rc)) + ")");
		}
		return out.size() - s_.avail_out;
	}

private:
	Stream &base_;
	lzma_stream s_ = LZMA_STREAM_INIT;
	std::array<std::byte, chunk> in_ {};
	bool eof_ = false;
	bool done_ = false;
};

class Bzip2Stream final : public Stream {
public:
	explicit Bzip2Stream(Stream &base) : base_(base) { start(); }
	~Bzip2Stream() override { BZ2_bzDecompressEnd(&s_); }
	Bzip2Stream(const Bzip2Stream &) = delete;
	Bzip2Stream &operator=(const Bzip2Stream &) = delete;

	std::size_t read(std::span<std::byte> out) override
	{
		std::size_t produced = 0;
		while (produced < out.size() && !done_) {
			if (s_.avail_in == 0) {
				const std::size_t got = base_.read(in_);
				if (got == 0) {
					if (ended_) {
						done_ = true;
						break;
					}
					fail(ErrorKind::truncated, "bzip2: compressed stream ends early");
				}
				s_.next_in = reinterpret_cast<char *>(in_.data());
				s_.avail_in = static_cast<unsigned>(got);
			}
			if (ended_) {
				// Another bzip2 stream follows the last one (pbzip2 output).
				char *const next = s_.next_in;
				const unsigned avail = s_.avail_in;
				BZ2_bzDecompressEnd(&s_);
				start();
				s_.next_in = next;
				s_.avail_in = avail;
				ended_ = false;
			}
			const std::size_t room = std::min<std::size_t>(out.size() - produced, 1u << 30);
			s_.next_out = reinterpret_cast<char *>(out.data() + produced);
			s_.avail_out = static_cast<unsigned>(room);
			const int rc = BZ2_bzDecompress(&s_);
			produced += room - s_.avail_out;
			if (rc == BZ_STREAM_END)
				ended_ = true;
			else if (rc != BZ_OK)
				fail(ErrorKind::corrupt, "bzip2: invalid data (code " + std::to_string(rc) + ")");
		}
		return produced;
	}

private:
	void start()
	{
		s_ = bz_stream {};
		if (BZ2_bzDecompressInit(&s_, 0, 0) != BZ_OK)
			fail(ErrorKind::io, "bzip2: cannot start a decoder");
	}

	Stream &base_;
	bz_stream s_ {};
	std::array<std::byte, chunk> in_ {};
	bool ended_ = false;
	bool done_ = false;
};

#if FIRMARIUM_APPLE_COMPRESSION
// Brotli through Apple's Compression framework (macOS 12, iOS 15 and later).
class BrotliStream final : public Stream {
public:
	explicit BrotliStream(Stream &base) : base_(base)
	{
		if (compression_stream_init(&s_, COMPRESSION_STREAM_DECODE, COMPRESSION_BROTLI) != COMPRESSION_STATUS_OK)
			fail(ErrorKind::io, "brotli: cannot start a decoder");
	}
	~BrotliStream() override { compression_stream_destroy(&s_); }
	BrotliStream(const BrotliStream &) = delete;
	BrotliStream &operator=(const BrotliStream &) = delete;

	std::size_t read(std::span<std::byte> out) override
	{
		s_.dst_ptr = reinterpret_cast<uint8_t *>(out.data());
		s_.dst_size = out.size();
		while (s_.dst_size > 0 && !done_) {
			if (s_.src_size == 0 && !eof_) {
				const std::size_t got = base_.read(in_);
				s_.src_ptr = reinterpret_cast<const uint8_t *>(in_.data());
				s_.src_size = got;
				eof_ = got == 0;
			}
			const compression_status rc = compression_stream_process(&s_, eof_ ? COMPRESSION_STREAM_FINALIZE : 0);
			if (rc == COMPRESSION_STATUS_END)
				done_ = true;
			else if (rc == COMPRESSION_STATUS_ERROR)
				fail(eof_ ? ErrorKind::truncated : ErrorKind::corrupt, "brotli: invalid or truncated data");
			else if (eof_ && s_.dst_size > 0)
				fail(ErrorKind::truncated, "brotli: compressed stream ends early");
		}
		return out.size() - s_.dst_size;
	}

private:
	Stream &base_;
	compression_stream s_ {};
	std::array<std::byte, chunk> in_ {};
	bool eof_ = false;
	bool done_ = false;
};
#else
class BrotliStream final : public Stream {
public:
	explicit BrotliStream(Stream &base) : base_(base)
	{
		state_ = BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
		if (!state_)
			fail(ErrorKind::io, "brotli: cannot start a decoder");
	}
	~BrotliStream() override { BrotliDecoderDestroyInstance(state_); }
	BrotliStream(const BrotliStream &) = delete;
	BrotliStream &operator=(const BrotliStream &) = delete;

	std::size_t read(std::span<std::byte> out) override
	{
		std::size_t availOut = out.size();
		auto *nextOut = reinterpret_cast<uint8_t *>(out.data());
		while (availOut > 0 && !done_) {
			if (availIn_ == 0 && need_) {
				const std::size_t got = base_.read(in_);
				if (got == 0)
					fail(ErrorKind::truncated, "brotli: compressed stream ends early");
				nextIn_ = reinterpret_cast<const uint8_t *>(in_.data());
				availIn_ = got;
			}
			const BrotliDecoderResult rc = BrotliDecoderDecompressStream(state_, &availIn_, &nextIn_,
				&availOut, &nextOut, nullptr);
			if (rc == BROTLI_DECODER_RESULT_SUCCESS)
				done_ = true;
			else if (rc == BROTLI_DECODER_RESULT_ERROR)
				fail(ErrorKind::corrupt, std::string("brotli: ") +
						BrotliDecoderErrorString(BrotliDecoderGetErrorCode(state_)));
			need_ = rc == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT;
		}
		return out.size() - availOut;
	}

private:
	Stream &base_;
	BrotliDecoderState *state_ = nullptr;
	std::array<std::byte, chunk> in_ {};
	const uint8_t *nextIn_ = nullptr;
	std::size_t availIn_ = 0;
	bool need_ = true;
	bool done_ = false;
};

#endif

#if FIRMARIUM_HAVE_ZSTD
class ZstdStream final : public Stream {
public:
	explicit ZstdStream(Stream &base) : base_(base)
	{
		d_ = ZSTD_createDStream();
		if (!d_)
			fail(ErrorKind::io, "zstd: cannot start a decoder");
		ZSTD_DCtx_setParameter(d_, ZSTD_d_windowLogMax, 31);
	}
	~ZstdStream() override { ZSTD_freeDStream(d_); }
	ZstdStream(const ZstdStream &) = delete;
	ZstdStream &operator=(const ZstdStream &) = delete;

	std::size_t read(std::span<std::byte> out) override
	{
		ZSTD_outBuffer o {out.data(), out.size(), 0};
		while (o.pos < o.size) {
			if (in_.pos == in_.size) {
				const std::size_t got = base_.read(buffer_);
				if (got == 0) {
					if (frameEnded_)
						break;
					fail(ErrorKind::truncated, "zstd: compressed stream ends early");
				}
				in_ = ZSTD_inBuffer {buffer_.data(), got, 0};
			}
			const std::size_t rc = ZSTD_decompressStream(d_, &o, &in_);
			if (ZSTD_isError(rc))
				fail(ErrorKind::corrupt, std::string("zstd: ") + ZSTD_getErrorName(rc));
			frameEnded_ = rc == 0;
		}
		return o.pos;
	}

private:
	Stream &base_;
	ZSTD_DStream *d_ = nullptr;
	std::array<std::byte, chunk> buffer_ {};
	ZSTD_inBuffer in_ {nullptr, 0, 0};
	bool frameEnded_ = false;
};
#endif

// The LZ4 frame format (and the legacy frame) over lz4DecodeBlock.
class Lz4FrameStream final : public Stream {
public:
	explicit Lz4FrameStream(Stream &base) : base_(base) {}

	std::size_t read(std::span<std::byte> out) override
	{
		std::size_t done = 0;
		while (done < out.size()) {
			if (cursor_ == window_.size()) {
				if (!nextBlock())
					break;
			}
			const std::size_t take = std::min(out.size() - done, window_.size() - cursor_);
			std::memcpy(out.data() + done, window_.data() + cursor_, take);
			cursor_ += take;
			done += take;
		}
		return done;
	}

private:
	bool readU32(std::uint32_t &value, bool allowEnd)
	{
		std::array<std::byte, 4> b {};
		std::size_t got = 0;
		while (got < 4) {
			const std::size_t n = base_.read(std::span(b).subspan(got));
			if (n == 0) {
				if (got == 0 && allowEnd)
					return false;
				fail(ErrorKind::truncated, "lz4: frame ends early");
			}
			got += n;
		}
		value = bytes::le32(b, 0);
		return true;
	}

	bool startFrame()
	{
		std::uint32_t magic = 0;
		for (;;) {
			if (!readU32(magic, true))
				return false;
			if ((magic & 0xfffffff0u) == 0x184d2a50u) { // skippable frame
				std::uint32_t length = 0;
				readU32(length, false);
				base_.skip(length, "lz4 skippable frame");
				continue;
			}
			break;
		}
		if (magic == 0x184c2102u) {
			legacy_ = true;
			inFrame_ = true;
			return true;
		}
		if (magic != 0x184d2204u)
			fail(ErrorKind::badMagic, "lz4: not an LZ4 frame");
		legacy_ = false;
		std::array<std::byte, 2> fd {};
		base_.readExact(fd, "lz4 frame descriptor");
		const unsigned flg = static_cast<unsigned>(fd[0]);
		if ((flg >> 6) != 1)
			fail(ErrorKind::unsupported, "lz4: unknown frame version");
		linked_ = !(flg & 0x20);
		blockChecksum_ = flg & 0x10;
		contentChecksum_ = flg & 0x04;
		if (flg & 0x08)
			base_.skip(8, "lz4 content size");
		if (flg & 0x01)
			base_.skip(4, "lz4 dictionary id");
		base_.skip(1, "lz4 header checksum");
		inFrame_ = true;
		window_.clear();
		cursor_ = 0;
		return true;
	}

	bool nextBlock()
	{
		for (;;) {
			if (!inFrame_ && !startFrame())
				return false;
			std::uint32_t size = 0;
			if (!readU32(size, legacy_)) {
				inFrame_ = false;
				return false;
			}
			if (legacy_ && size == 0x184c2102u)
				continue; // another legacy frame
			if (legacy_ && (size == 0x184d2204u || (size & 0xfffffff0u) == 0x184d2a50u))
				fail(ErrorKind::unsupported, "lz4: a modern frame after a legacy one");
			if (!legacy_ && size == 0) {
				if (contentChecksum_)
					base_.skip(4, "lz4 content checksum");
				inFrame_ = false;
				continue;
			}
			const bool stored = !legacy_ && (size & 0x80000000u);
			size &= 0x7fffffffu;
			if (size > (8u << 20))
				fail(ErrorKind::corrupt, "lz4: block larger than 8 MiB");
			src_.resize(size);
			base_.readExact(src_, "lz4 block");
			if (blockChecksum_ && !legacy_)
				base_.skip(4, "lz4 block checksum");
			// Keep 64 KiB of history for linked blocks.
			if (linked_ && !legacy_ && window_.size() > 65536) {
				window_.erase(window_.begin(), window_.end() - 65536);
			} else if (!linked_ || legacy_) {
				window_.clear();
			}
			cursor_ = window_.size();
			if (stored) {
				window_.insert(window_.end(), src_.begin(), src_.end());
			} else {
				const std::size_t limit = window_.size() + (legacy_ ? (8u << 20) : (4u << 20));
				lz4DecodeBlock(src_, window_, limit);
			}
			if (cursor_ < window_.size())
				return true;
		}
	}

	Stream &base_;
	std::vector<std::byte> window_;
	std::vector<std::byte> src_;
	std::size_t cursor_ = 0;
	bool inFrame_ = false;
	bool legacy_ = false;
	bool linked_ = true;
	bool blockChecksum_ = false;
	bool contentChecksum_ = false;
};

} // namespace

std::size_t lz4DecodeBlock(std::span<const std::byte> src, std::vector<std::byte> &out, std::size_t limit)
{
	const std::size_t start = out.size();
	std::size_t ip = 0;
	auto byteAt = [&](std::size_t i) {
		if (i >= src.size())
			fail(ErrorKind::corrupt, "lz4: block ends inside a sequence");
		return static_cast<std::size_t>(src[i]);
	};
	while (ip < src.size() && out.size() < limit) {
		const std::size_t token = byteAt(ip++);
		std::size_t literals = token >> 4;
		if (literals == 15) {
			std::size_t extra = 0;
			do {
				extra = byteAt(ip++);
				literals += extra;
			} while (extra == 255);
		}
		if (literals > src.size() - ip)
			fail(ErrorKind::corrupt, "lz4: literals run past the block");
		const std::size_t copy = std::min(literals, limit - out.size());
		out.insert(out.end(), src.begin() + static_cast<std::ptrdiff_t>(ip),
			src.begin() + static_cast<std::ptrdiff_t>(ip + copy));
		ip += literals;
		if (ip >= src.size() || out.size() >= limit)
			break; // the last sequence has literals only
		if (src.size() - ip < 2)
			fail(ErrorKind::corrupt, "lz4: block ends inside a match offset");
		const std::size_t offset = byteAt(ip) | (byteAt(ip + 1) << 8);
		ip += 2;
		if (offset == 0 || offset > out.size())
			fail(ErrorKind::corrupt, "lz4: match reaches before the output");
		std::size_t length = (token & 15) + 4;
		if ((token & 15) == 15) {
			std::size_t extra = 0;
			do {
				extra = byteAt(ip++);
				length += extra;
			} while (extra == 255);
		}
		length = std::min(length, limit - out.size());
		std::size_t from = out.size() - offset;
		for (std::size_t i = 0; i < length; ++i)
			out.push_back(out[from++]);
	}
	return out.size() - start;
}

std::unique_ptr<Stream> decompress(Compression compression, Stream &base)
{
	switch (compression) {
	case Compression::gzip: return std::make_unique<InflateStream>(base, 15 + 32);
	case Compression::zlib: return std::make_unique<InflateStream>(base, 15);
	case Compression::deflate: return std::make_unique<InflateStream>(base, -15);
	case Compression::xz: return std::make_unique<XzStream>(base);
	case Compression::bzip2: return std::make_unique<Bzip2Stream>(base);
	case Compression::brotli: return std::make_unique<BrotliStream>(base);
	case Compression::lz4: return std::make_unique<Lz4FrameStream>(base);
	case Compression::zstd:
#if FIRMARIUM_HAVE_ZSTD
		return std::make_unique<ZstdStream>(base);
#else
		fail(ErrorKind::unsupported, "zstd: this build has no zstd decoder");
#endif
	case Compression::none: break;
	}
	fail(ErrorKind::unsupported, "no decoder for this compression");
}

} // namespace firmarium
