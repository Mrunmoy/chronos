// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file critical_section.hpp
/// @brief Interrupt-masking core::lock_interface implementations for single-core Cortex-M.
///
/// * @ref primask_lock masks every configurable-priority exception (PRIMASK). Available on all
///   Cortex-M profiles, including Cortex-M0/M0+ (Armv6-M).
/// * @ref basepri_lock masks only exceptions at or below a priority threshold (BASEPRI), so
///   higher-priority interrupts keep running; those must then never call Chronos writers or
///   blocking readers. Armv7-M / Armv8-M Mainline only: Armv6-M has no BASEPRI, so on Cortex-M0/M0+
///   use primask_lock (or an RTOS critical section, which is PRIMASK-based there too).
///
/// Both save and restore the previous mask, so they nest and are usable from handlers. They are
/// not SMP locks: on multi-core parts (RP2040, dual-core STM32H7) a cross-core writer needs a
/// hardware spinlock in addition.
///
/// Cortex-M7 r0p1 erratum 837070: a BASEPRI write may not take effect for the next instruction;
/// the documented workaround (CPSID I around MSR BASEPRI) is applied when CHRONOS_CM7_R0P1 is
/// defined.
///
/// The classes are only declared when compiling for an M-profile core (__ARM_ARCH_PROFILE 'M');
/// on other targets this header declares nothing.
///
/// Validated: QEMU mps2 firmware uses primask_lock (an385/an386/an500) and basepri_lock
/// (an385/an386/an500) as the timekeeper writer lock while ISRs update the timekeeper.

#pragma once

#include "chronos/core/lock.hpp"

#include <cstdint>

#if defined(__ARM_ARCH_PROFILE) && (__ARM_ARCH_PROFILE == 'M')

namespace chronos::adapters::cortex_m
{

class primask_lock final : public core::lock_interface
{
public:
    void lock() noexcept override
    {
        uint32_t primask = 0;
        __asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask)::"memory");
        // Saved after masking: only this context can run until unlock().
        m_saved[m_depth++] = primask;
    }

    void unlock() noexcept override
    {
        const uint32_t primask = m_saved[--m_depth];
        __asm volatile("msr primask, %0" ::"r"(primask) : "memory");
    }

private:
    static constexpr uint32_t k_max_nesting = 8;
    uint32_t m_saved[k_max_nesting]{};
    uint32_t m_depth{0};
};

#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_8M_MAIN__) || \
    defined(__ARM_ARCH_8_1M_MAIN__)

/// @brief Masks exceptions whose priority value is >= @p Threshold (numerically).
/// @tparam Threshold Priority value already shifted into the implemented upper bits
///         (e.g. 0x40 masks priorities 0x40..0xFF on a core with 2+ priority bits).
template <uint8_t Threshold>
class basepri_lock final : public core::lock_interface
{
    static_assert(Threshold != 0U, "BASEPRI 0 disables masking");

public:
    void lock() noexcept override
    {
        uint32_t old = 0;
        __asm volatile("mrs %0, basepri" : "=r"(old)::"memory");
#if defined(CHRONOS_CM7_R0P1)
        __asm volatile("cpsid i\n\tmsr basepri_max, %0\n\tcpsie i" ::"r"(uint32_t{Threshold}) : "memory");
#else
        // BASEPRI_MAX only ever raises the mask, so nesting inside a stricter section is safe.
        __asm volatile("msr basepri_max, %0" ::"r"(uint32_t{Threshold}) : "memory");
#endif
        __asm volatile("isb" ::: "memory");
        m_saved[m_depth++] = old;
    }

    void unlock() noexcept override
    {
        const uint32_t old = m_saved[--m_depth];
        __asm volatile("msr basepri, %0" ::"r"(old) : "memory");
    }

private:
    static constexpr uint32_t k_max_nesting = 8;
    uint32_t m_saved[k_max_nesting]{};
    uint32_t m_depth{0};
};

#endif // Armv7-M / Armv8-M Mainline

} // namespace chronos::adapters::cortex_m

#endif // M profile
