// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file cpsr_lock.hpp
/// @brief CPSR.I interrupt-masking lock for single-core Cortex-A9.
///
/// Masks IRQs with CPSID/CPSIE only (never MSR CPSR_c, which can disturb mode bits).
/// Nesting restores whether IRQs were previously unmasked. Not an SMP lock. Declared only
/// for A-profile Arm32 (__ARM_ARCH_PROFILE == 'A').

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
        m_irq_was_unmasked[m_depth++] = (cpsr & 0x80U) == 0U;
    }

    void unlock() noexcept override
    {
        const bool unmask = m_irq_was_unmasked[--m_depth];
        if (unmask)
        {
            __asm volatile("cpsie i" ::: "memory");
        }
    }

private:
    static constexpr uint32_t k_max_nesting = 8;
    bool m_irq_was_unmasked[k_max_nesting]{};
    uint32_t m_depth{0};
};

} // namespace chronos::adapters::cortex_a9

#endif
