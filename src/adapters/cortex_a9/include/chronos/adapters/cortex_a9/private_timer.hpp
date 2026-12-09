// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file private_timer.hpp
/// @brief Cortex-A9 MPCore private (per-core) timer as a relative oneshot clockevent.
///
/// Architecture: DDI0407G §4.3 "Private timer". 32-bit down-counter with Load, Counter,
/// Control (Enable / Auto-reload / IRQ Enable / Prescaler), Interrupt Status (W1C). PPI 29.
/// Deadlines are absolute ticks of a paired clocksource; the hardware is armed with
/// (deadline - now). Past deadlines soft-trigger immediately.
///
/// Validated: host logic tests with injected registers; QEMU vexpress-a9 polls status.

#pragma once

#include "chronos/adapters/cortex_a9/mmio.hpp"
#include "chronos/clockevent/clockevent.hpp"
#include "chronos/clocksource/clocksource.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::adapters::cortex_a9
{

inline constexpr uint32_t k_pt_ctrl_enable = 1U << 0U;
inline constexpr uint32_t k_pt_ctrl_auto_reload = 1U << 1U;
inline constexpr uint32_t k_pt_ctrl_irq_enable = 1U << 2U;

/// @brief Relative private-timer clockevent. @p Regs: set_load, set_counter, set_control,
///        clear_status, set_pending, status().
template <typename Regs>
class private_timer_clockevent final : public clockevent::clockevent_device
{
public:
    private_timer_clockevent(const ::chronos::clocksource::clocksource& source,
                             Regs& regs) noexcept
        : m_source(source)
        , m_regs(regs)
    {
        m_info.source_frequency_hz = source.info().frequency_hz;
        m_info.features = clockevent::clockevent_features::oneshot;
        m_info.min_delta_ticks = 1U;
        m_info.max_delta_ticks = 0xFFFF'FFFFU;
    }

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override
    {
        return m_info;
    }

    void set_handler(clockevent::clockevent_handler* handler) noexcept override
    {
        m_handler.store(handler, std::memory_order_release);
    }

    [[nodiscard]] errc program(ticks deadline) noexcept override
    {
        const uint64_t now = m_source.read();
        if (deadline.value > now && deadline.value - now > m_info.max_delta_ticks)
        {
            return errc::out_of_range;
        }
        m_deadline = deadline.value;
        m_armed = true;
        if (deadline.value <= now)
        {
            m_regs.set_control(0U);
            m_regs.clear_status();
            m_regs.set_pending();
            return errc::ok;
        }
        const auto value = static_cast<uint32_t>(deadline.value - now);
        m_regs.set_control(0U);
        m_regs.set_load(value);
        m_regs.set_counter(value);
        m_regs.clear_status();
        m_regs.set_control(k_pt_ctrl_enable | k_pt_ctrl_irq_enable);
        return errc::ok;
    }

    void cancel() noexcept override
    {
        m_armed = false;
        m_regs.set_control(0U);
        m_regs.clear_status();
    }

    void on_interrupt() noexcept
    {
        m_regs.set_control(0U);
        m_regs.clear_status();
        if (!m_armed)
        {
            return;
        }
        const uint64_t now = m_source.read();
        if (now < m_deadline)
        {
            // Early relative expiry: re-arm remainder.
            const auto value = static_cast<uint32_t>(m_deadline - now);
            m_regs.set_load(value);
            m_regs.set_counter(value);
            m_regs.set_control(k_pt_ctrl_enable | k_pt_ctrl_irq_enable);
            return;
        }
        m_armed = false;
        clockevent::clockevent_handler* h = m_handler.load(std::memory_order_acquire);
        if (h != nullptr)
        {
            h->on_clockevent(ticks{now});
        }
    }

    [[nodiscard]] bool armed() const noexcept
    {
        return m_armed;
    }
    [[nodiscard]] bool status_asserted() const noexcept
    {
        return m_regs.status();
    }

private:
    const ::chronos::clocksource::clocksource& m_source;
    Regs& m_regs;
    clockevent::clockevent_info m_info{};
    std::atomic<clockevent::clockevent_handler*> m_handler{nullptr};
    uint64_t m_deadline{0};
    bool m_armed{false};
};

#if defined(__arm__) && !defined(__aarch64__)

/// @brief MMIO binding for the private timer at PERIPHBASE+0x600.
class private_timer_mmio
{
public:
    static constexpr uintptr_t k_load = 0x00U;
    static constexpr uintptr_t k_counter = 0x04U;
    static constexpr uintptr_t k_control = 0x08U;
    static constexpr uintptr_t k_status = 0x0CU;

    constexpr explicit private_timer_mmio(uintptr_t base) noexcept
        : m_base(base)
        , m_soft_pending(false)
    {
    }

    void set_load(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_load) = v;
    }
    void set_counter(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_counter) = v;
    }
    [[nodiscard]] uint32_t counter() const noexcept
    {
        // Reading Counter advances QEMU's private-timer ptimer in TCG, matching
        // the global-timer poll pattern used by the vexpress firmware smoke.
        return detail::reg(m_base + k_counter);
    }
    void set_control(uint32_t v) const noexcept
    {
        detail::reg(m_base + k_control) = v;
    }
    void clear_status() const noexcept
    {
        detail::reg(m_base + k_status) = 1U;
        m_soft_pending = false;
    }
    void set_pending() const noexcept
    {
        m_soft_pending = true;
    }
    [[nodiscard]] bool status() const noexcept
    {
        return m_soft_pending || ((detail::reg(m_base + k_status) & 1U) != 0U);
    }

private:
    uintptr_t m_base;
    mutable bool m_soft_pending;
};

#endif // __arm__ && !__aarch64__

} // namespace chronos::adapters::cortex_a9
