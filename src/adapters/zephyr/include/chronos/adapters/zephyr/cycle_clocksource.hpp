// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file cycle_clocksource.hpp
/// @brief Clocksource over Zephyr's hardware cycle counter (k_cycle_get_64).
///
/// Frequency is sys_clock_hw_cycles_per_sec(). Requires CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER
/// (enabled on native_sim). read() is valid from threads and ISRs.

#pragma once

#include "chronos/clocksource/clocksource.hpp"

#include <cstdint>

namespace chronos::adapters::zephyr_rtos
{

class cycle_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    /// @param tolerance_ppm Worst-case oscillator tolerance advertised to timekeeping.
    explicit cycle_clocksource(uint32_t tolerance_ppm = 50) noexcept;

    [[nodiscard]] uint64_t read() const noexcept override;
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override;

private:
    ::chronos::clocksource::clocksource_info m_info{};
};

} // namespace chronos::adapters::zephyr_rtos
