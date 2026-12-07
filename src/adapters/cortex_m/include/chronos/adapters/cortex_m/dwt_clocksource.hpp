// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file dwt_clocksource.hpp
/// @brief Clocksource over the DWT cycle counter (CYCCNT) of Cortex-M3/M4/M7/M33.
///
/// CYCCNT is a 32-bit up-counter at the core clock with no overflow interrupt, so the clocksource
/// reports width 32 and relies on the timekeeper observing it more often than
/// max_observation_interval() (2^32 / f_cpu: 171 s at 25 MHz, 8.9 s at 480 MHz).
///
/// Required capabilities: Armv7-M or Armv8-M Mainline with the DWT cycle counter implemented
/// (DWT_CTRL.NOCYCCNT = 0). Not available on Cortex-M0/M0+ (Armv6-M has no CYCCNT); instantiation
/// for Armv6-M fails to compile. The core clock must not change while in use (no DVFS), and
/// CYCCNT stops while the core sleeps (WFI/WFE) on most implementations, so this is a
/// fine-grained timestamp source for active code, not a timekeeping base across sleep.
/// A debugger may also reset or disable it.
///
/// Context: read() from any context (a single 32-bit load). SMP: per core.
///
/// Validated: host unit test with a simulated counter; compiled for cortex-m4/m7. Not executed:
/// QEMU does not model the DWT cycle counter (the QEMU firmware reports this as a skip).

#pragma once

#include "chronos/clocksource/clocksource.hpp"

#include <cstdint>

namespace chronos::adapters::cortex_m
{

/// @p Regs provides `uint32_t cycles() const` (see dwt_mmio).
template <typename Regs>
class dwt_clocksource final : public ::chronos::clocksource::clocksource
{
#if defined(__ARM_ARCH_6M__)
    static_assert(sizeof(Regs) == 0U, "Armv6-M (Cortex-M0/M0+) has no DWT cycle counter");
#endif

public:
    constexpr dwt_clocksource(const Regs& regs, uint64_t cpu_hz, uint32_t tolerance_ppm = 100) noexcept
        : m_regs(regs)
    {
        m_info.frequency_hz = cpu_hz;
        m_info.width_bits = 32U;
        m_info.flags = ::chronos::clocksource::clocksource_flags::per_cpu;
        m_info.frequency_tolerance_ppm = tolerance_ppm;
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        return m_regs.cycles();
    }

    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    const Regs& m_regs;
    ::chronos::clocksource::clocksource_info m_info{};
};

} // namespace chronos::adapters::cortex_m
