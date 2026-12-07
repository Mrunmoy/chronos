// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file vexpress.hpp
/// @brief Versatile Express CA9 (QEMU -M vexpress-a9) MPCore peripheral map.
///
/// Addresses from QEMU hw/arm/vexpress.c (`a9_daughterboard_init`: A9MPCore at
/// 0x1e000000) and Arm Cortex-A9 MPCore TRM (DDI0407G) §4 private memory map:
/// SCU 0x000, GIC CPU 0x100, Global Timer 0x200, Private Timer 0x600,
/// GIC Distributor 0x1000. PPI IDs: global timer 27, private timer 29,
/// watchdog 30 (DDI0407G §2.3 / QEMU a9mpcore.c wiring).
///
/// QEMU's a9gtimer advances one count every (prescaler+1)*10 ns of virtual time,
/// so with prescaler 0 the effective rate is 100 MHz.

#pragma once

#include <cstdint>

namespace chronos::adapters::cortex_a9::vexpress
{

inline constexpr uintptr_t k_mpcore_base = 0x1E00'0000U;
inline constexpr uintptr_t k_gic_cpu_base = k_mpcore_base + 0x100U;
inline constexpr uintptr_t k_global_timer_base = k_mpcore_base + 0x200U;
inline constexpr uintptr_t k_private_timer_base = k_mpcore_base + 0x600U;
inline constexpr uintptr_t k_gic_dist_base = k_mpcore_base + 0x1000U;

inline constexpr uint32_t k_global_timer_ppi = 27U;
inline constexpr uint32_t k_private_timer_ppi = 29U;

/// @brief Effective global-timer rate under QEMU with CONTROL.Prescaler = 0.
inline constexpr uint32_t k_qemu_global_timer_hz = 100'000'000U;

} // namespace chronos::adapters::cortex_a9::vexpress
