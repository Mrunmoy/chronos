// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Shared simulated clocksource for host examples (not hardware).

#pragma once

#include <chronos/clocksource/clocksource.hpp>

#include <cstdint>

namespace chronos::examples
{

class sim_counter final : public chronos::clocksource::clocksource
{
public:
    explicit sim_counter(uint64_t frequency_hz = 1'000'000, uint32_t width_bits = 32)
    {
        m_info.frequency_hz = frequency_hz;
        m_info.width_bits = width_bits;
        m_info.flags = chronos::clocksource::clocksource_flags::stable;
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_value;
    }

    [[nodiscard]] const chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

    void set(uint64_t v) noexcept
    {
        m_value = v;
    }

    void advance(uint64_t ticks) noexcept
    {
        m_value += ticks;
    }

private:
    uint64_t m_value{0};
    chronos::clocksource::clocksource_info m_info{};
};

} // namespace chronos::examples
