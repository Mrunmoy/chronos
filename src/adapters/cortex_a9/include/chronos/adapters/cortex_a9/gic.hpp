// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file gic.hpp
/// @brief Minimal GICv1 distributor + CPU interface helpers for Cortex-A9 PPIs.
///
/// Architecture: Arm GIC Architecture Spec (IHI0048) + DDI0407G §3 (GIC in the MPCore).
/// Enough to enable one PPI (e.g. global timer 27 / private timer 29), set priority, and
/// observe pending/acknowledge state. Full IRQ vector delivery is left to the integrator's
/// exception table; QEMU smoke polls distributor pending / CPU HPPIR after programming.
///
/// Register offsets (GIC distributor / CPU interface): CTLR, TYPER, ISENABLERn,
/// ICENABLERn, ISPENDRn, ICPENDRn, IPRIORITYRn, ITARGETSRn, ICFGR; CPU: CTLR, PMR, BPR,
/// IAR, EOIR, HPPIR.

#pragma once

#include "chronos/adapters/cortex_a9/mmio.hpp"

#include <cstdint>

namespace chronos::adapters::cortex_a9
{

inline constexpr uint32_t k_gic_ctlr_enable = 1U << 0U;

/// @brief Thin GIC programming facade over injected distributor/CPU register views.
template <typename Dist, typename Cpu>
class gic_controller
{
public:
    gic_controller(Dist& dist, Cpu& cpu) noexcept
        : m_dist(dist)
        , m_cpu(cpu)
    {
    }

    /// @brief Enable distributor + CPU interface; set PMR to accept all priorities.
    void enable() noexcept
    {
        m_dist.write_ctlr(0U);
        m_cpu.write_ctlr(0U);
        m_cpu.write_pmr(0xFFU);
        m_dist.write_ctlr(k_gic_ctlr_enable);
        m_cpu.write_ctlr(k_gic_ctlr_enable);
    }

    /// @brief Configure @p irq (SPI/PPI ID) as level, priority 0xA0, enabled, clear pending.
    void enable_irq(uint32_t irq) noexcept
    {
        const uint32_t reg = irq / 32U;
        const uint32_t bit = 1U << (irq % 32U);
        m_dist.write_icenabler(reg, bit);
        m_dist.write_icpendr(reg, bit);
        m_dist.write_ipriority(irq, 0xA0U);
        // PPIs/SGIs are banked per CPU; targets register is RAZ/WI for irq < 32.
        if (irq >= 32U)
        {
            m_dist.write_itargets(irq, 1U); // CPU0
        }
        m_dist.write_isenabler(reg, bit);
    }

    [[nodiscard]] bool irq_pending(uint32_t irq) const noexcept
    {
        const uint32_t reg = irq / 32U;
        const uint32_t bit = 1U << (irq % 32U);
        return (m_dist.read_ispendr(reg) & bit) != 0U;
    }

    [[nodiscard]] uint32_t highest_pending() const noexcept
    {
        return m_cpu.read_hppir() & 0x3FFU;
    }

    /// @brief Acknowledge and end an interrupt (for integrators that take the IRQ).
    [[nodiscard]] uint32_t acknowledge() noexcept
    {
        return m_cpu.read_iar() & 0x3FFU;
    }
    void end(uint32_t irq) noexcept
    {
        m_cpu.write_eoir(irq);
    }

private:
    Dist& m_dist;
    Cpu& m_cpu;
};

#if defined(__arm__) && !defined(__aarch64__)

class gic_distributor_mmio
{
public:
    static constexpr uintptr_t k_ctlr = 0x000U;
    static constexpr uintptr_t k_isenabler = 0x100U;
    static constexpr uintptr_t k_icenabler = 0x180U;
    static constexpr uintptr_t k_ispendr = 0x200U;
    static constexpr uintptr_t k_icpendr = 0x280U;
    static constexpr uintptr_t k_ipriority = 0x400U;
    static constexpr uintptr_t k_itargets = 0x800U;

    constexpr explicit gic_distributor_mmio(uintptr_t base) noexcept
        : m_base(base)
    {
    }

    void write_ctlr(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_ctlr) = v;
    }
    void write_isenabler(uint32_t index, uint32_t bits) const noexcept
    {
        detail::reg(m_base + k_isenabler + index * 4U) = bits;
    }
    void write_icenabler(uint32_t index, uint32_t bits) const noexcept
    {
        detail::reg(m_base + k_icenabler + index * 4U) = bits;
    }
    void write_icpendr(uint32_t index, uint32_t bits) const noexcept
    {
        detail::reg(m_base + k_icpendr + index * 4U) = bits;
    }
    [[nodiscard]] uint32_t read_ispendr(uint32_t index) const noexcept
    {
        return detail::reg(m_base + k_ispendr + index * 4U);
    }
    void write_ipriority(uint32_t irq, uint8_t pri) const noexcept
    {
        volatile uint8_t* p =
            reinterpret_cast<volatile uint8_t*>(m_base + k_ipriority + irq);
        *p = pri;
    }
    void write_itargets(uint32_t irq, uint8_t targets) const noexcept
    {
        volatile uint8_t* p =
            reinterpret_cast<volatile uint8_t*>(m_base + k_itargets + irq);
        *p = targets;
    }

private:
    uintptr_t m_base;
};

class gic_cpu_mmio
{
public:
    static constexpr uintptr_t k_ctlr = 0x00U;
    static constexpr uintptr_t k_pmr = 0x04U;
    static constexpr uintptr_t k_bpr = 0x08U;
    static constexpr uintptr_t k_iar = 0x0CU;
    static constexpr uintptr_t k_eoir = 0x10U;
    static constexpr uintptr_t k_hppir = 0x18U;

    constexpr explicit gic_cpu_mmio(uintptr_t base) noexcept
        : m_base(base)
    {
    }

    void write_ctlr(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_ctlr) = v;
    }
    void write_pmr(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_pmr) = v;
    }
    [[nodiscard]] uint32_t read_iar() const noexcept
    {
        return detail::reg(m_base + k_iar);
    }
    void write_eoir(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_eoir) = v;
    }
    [[nodiscard]] uint32_t read_hppir() const noexcept
    {
        return detail::reg(m_base + k_hppir);
    }

private:
    uintptr_t m_base;
};

#endif // __arm__ && !__aarch64__

} // namespace chronos::adapters::cortex_a9
