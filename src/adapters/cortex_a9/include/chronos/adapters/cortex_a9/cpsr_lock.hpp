// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file cpsr_lock.hpp
/// @brief CPSR.I interrupt-masking lock for single-core Cortex-A9.
///
/// Masks IRQs (CPSID i / MSR CPSR_c) while leaving FIQ alone. Nesting restores the previous
/// I bit. Not an SMP lock. Declared only for A-profile Arm32 (__ARM_ARCH_PROFILE == 'A').

#pragma once

#include "chronos/core/lock.hpp"

#include <cstdint>

#if defined(__ARM_ARCH_PROFILE) && (__ARM_ARCH_PROFILE == 'A') && !defined(__aarch64__)

namespace chronos::adapters::cortex_a9
{

class cpsr_irq_lock final : public core::lock_interface
{
public:
    void lock() noexcept override
    {
        uint32_t cpsr = 0;
        __asm volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr)::"memory");
        m_saved[m_depth++] = cpsr;
    }

    void unlock() noexcept override
    {
        const uint32_t cpsr = m_saved[--m_depth];
        // Restore only the I bit from the saved CPSR.
        uint32_t cur = 0;
        __asm volatile("mrs %0, cpsr" : "=r"(cur));
        const uint32_t next = (cur & ~uint32_t{0x80U}) | (cpsr & 0x80U);
        __asm volatile("msr cpsr_c, %0" ::"r"(next) : "memory");
    }

private:
    static constexpr uint32_t k_max_nesting = 8;
    uint32_t m_saved[k_max_nesting]{};
    uint32_t m_depth{0};
};

} // namespace chronos::adapters::cortex_a9

#endif
