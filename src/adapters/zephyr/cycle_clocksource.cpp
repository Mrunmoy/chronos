// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/zephyr/cycle_clocksource.hpp"

#include <zephyr/kernel.h>
#include <zephyr/sys/time_units.h>

namespace chronos::adapters::zephyr_rtos
{

cycle_clocksource::cycle_clocksource(uint32_t tolerance_ppm) noexcept
{
    m_info.frequency_hz = sys_clock_hw_cycles_per_sec();
    m_info.width_bits = 64;
    m_info.direction = ::chronos::clocksource::count_direction::up;
    m_info.flags = ::chronos::clocksource::clocksource_flags::stable;
    m_info.frequency_tolerance_ppm = tolerance_ppm;
}

uint64_t cycle_clocksource::read() const noexcept
{
    return k_cycle_get_64();
}

const ::chronos::clocksource::clocksource_info& cycle_clocksource::info() const noexcept
{
    return m_info;
}

} // namespace chronos::adapters::zephyr_rtos
