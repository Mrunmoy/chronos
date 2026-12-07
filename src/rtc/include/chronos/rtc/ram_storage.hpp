// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file ram_storage.hpp
/// @brief byte_storage over caller-provided RAM, with fault injection for tests (failed and
///        torn writes). Also usable as real storage for battery-backed SRAM / backup registers
///        that are memory mapped.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/rtc/persistent_state.hpp"

#include <cstddef>
#include <cstring>
#include <span>

namespace chronos::rtc
{

class ram_storage final : public byte_storage
{
public:
    explicit ram_storage(std::span<std::byte> memory) noexcept
        : m_memory(memory)
    {
    }

    [[nodiscard]] std::size_t size() const noexcept override
    {
        return m_memory.size();
    }

    [[nodiscard]] errc read(std::size_t offset, std::span<std::byte> out) noexcept override
    {
        if (offset > m_memory.size() || out.size() > m_memory.size() - offset)
        {
            return errc::out_of_range;
        }
        if (!out.empty())
        {
            std::memcpy(out.data(), m_memory.data() + offset, out.size());
        }
        return errc::ok;
    }

    [[nodiscard]] errc write(std::size_t offset, std::span<const std::byte> data) noexcept override
    {
        if (offset > m_memory.size() || data.size() > m_memory.size() - offset)
        {
            return errc::out_of_range;
        }
        if (m_fail_writes)
        {
            return errc::unavailable;
        }
        std::size_t n = data.size();
        if (m_tear_next_write)
        {
            m_tear_next_write = false;
            n = n < m_tear_after ? n : m_tear_after; // simulate power loss mid-write
        }
        if (n != 0U)
        {
            std::memcpy(m_memory.data() + offset, data.data(), n);
        }
        ++m_writes;
        return n == data.size() ? errc::ok : errc::unavailable;
    }

    // ── fault injection ─────────────────────────────────────────

    void fail_writes(bool fail) noexcept
    {
        m_fail_writes = fail;
    }
    /// @brief Make the next write stop after @p bytes bytes (and report failure).
    void tear_next_write(std::size_t bytes) noexcept
    {
        m_tear_next_write = true;
        m_tear_after = bytes;
    }
    [[nodiscard]] std::size_t writes() const noexcept
    {
        return m_writes;
    }

private:
    std::span<std::byte> m_memory;
    bool m_fail_writes{false};
    bool m_tear_next_write{false};
    std::size_t m_tear_after{0};
    std::size_t m_writes{0};
};

} // namespace chronos::rtc
