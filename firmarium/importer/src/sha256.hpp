// SPDX-License-Identifier: GPL-2.0-or-later
// SHA-256 (FIPS 180-4), incremental.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace firmarium {

class Sha256 {
public:
	Sha256();
	void update(std::span<const std::byte> data);
	[[nodiscard]] std::array<std::uint8_t, 32> finish();
	[[nodiscard]] std::string hexFinish();

private:
	void block(const std::uint8_t *p);
	std::array<std::uint32_t, 8> h_;
	std::array<std::uint8_t, 64> buffer_ {};
	std::size_t used_ = 0;
	std::uint64_t length_ = 0;
};

} // namespace firmarium
