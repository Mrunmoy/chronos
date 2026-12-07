// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file manual_counter.hpp
/// @brief Test clocksource whose counter is advanced explicitly by the test.

#pragma once

#include "chronos/clocksource/clocksource.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::test
{

class manual_counter final : public ::chronos::clocksource::clocksource
{
public:
    explicit manual_counter(uint64_t hz, uint32_t width_bits = 64,
                            ::chronos::clocksource::clocksource_flags flags = ::chronos::clocksource::clocksource_flags::stable)
    {
        m_info.frequency_hz = hz;
        m_info.width_bits = width_bits;
        m_info.flags = flags;
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_count.load(std::memory_order_acquire) & m_info.mask();
    }

    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

    void advance(uint64_t ticks) noexcept
    {
        m_count.fetch_add(ticks, std::memory_order_acq_rel);
    }

    void set(uint64_t value) noexcept
    {
        m_count.store(value, std::memory_order_release);
    }

    /// @brief Unmasked total ticks advanced (the "true" extended count).
    [[nodiscard]] uint64_t total() const noexcept
    {
        return m_count.load(std::memory_order_acquire);
    }

    ::chronos::clocksource::clocksource_info& mutable_info() noexcept
    {
        return m_info;
    }

private:
    ::chronos::clocksource::clocksource_info m_info{};
    std::atomic<uint64_t> m_count{0};
};

} // namespace chronos::test
