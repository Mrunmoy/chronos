// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sha1.hpp
/// @brief Minimal streaming SHA-1 (FIPS 180-4), used only to check the integrity hash carried
///        by IANA/IERS leap-seconds.list files.
///
/// SHA-1 is not collision resistant. The leap file hash detects truncation and corruption; it
/// does not authenticate the file (anyone can recompute it). Authenticity must come from how
/// the file was obtained. Do not use this class for security purposes.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::calendar
{

class sha1
{
public:
    using digest = std::array<uint8_t, 20>;

    constexpr sha1() noexcept = default;

    /// @brief Append @p data. Total input is limited to 2^61 - 1 bytes (not checked).
    void update(std::span<const uint8_t> data) noexcept;
    void update(uint8_t byte) noexcept;

    /// @brief Finish and return the digest. The object must be reset() before reuse.
    [[nodiscard]] digest finish() noexcept;

    void reset() noexcept;

private:
    void compress() noexcept;

    std::array<uint32_t, 5> m_h{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
    std::array<uint8_t, 64> m_block{};
    std::size_t m_fill{0};
    uint64_t m_length{0};
};

} // namespace chronos::calendar
