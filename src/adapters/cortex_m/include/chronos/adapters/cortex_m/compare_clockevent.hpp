// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file compare_clockevent.hpp
/// @brief One-shot clockevent over an injected hardware compare/alarm timer binding.
///
/// The device keeps the deadline in paired-clocksource ticks and asks the binding to raise its
/// interrupt at or after that counter value. The interrupt handler re-reads the clocksource and
/// either delivers the expiry (deadline reached) or re-arms for the remainder, so bindings may
/// be approximate (relative countdown timers, compare registers narrower than the source,
/// programming skew): the device never fires early, and a deadline that passes while being
/// programmed is delivered by pending the interrupt in software.
///
/// Hardware ownership: Chronos does not drive timer peripherals itself. A @ref compare_timer
/// binding is a thin shim over the integrator's HAL (Hephaestus or a vendor SDK); cmsdk_timer.hpp
/// is a reference binding for the ARM CMSDK APB timer used on MPS2 boards and QEMU.
///
/// Contexts (single core):
/// * on_interrupt() is called from the timer's ISR; the handler runs there.
/// * program()/cancel() may be called from thread mode or from the handler. They take the
///   injected lock (e.g. a PRIMASK/BASEPRI critical section masking the timer IRQ) so the ISR
///   never sees a half-written 64-bit deadline.
/// * set_handler() publishes the pointer atomically; once it returns, a later interrupt does not
///   call the old handler. SMP: the ISR and callers must run on the same core.
///
/// Validated: host unit tests with a simulated compare timer (early expiry re-arm, past and
/// racing deadlines, cancel, handler removal) and on QEMU mps2 with the CMSDK binding driving
/// timekeeper updates (ctest label "qemu").

#pragma once

#include "chronos/clockevent/clockevent.hpp"
#include "chronos/clocksource/clocksource.hpp"
#include "chronos/core/lock.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::adapters::cortex_m
{

/// @brief Integrator-supplied alarm hardware binding.
class compare_timer
{
public:
    /// @brief Arrange an interrupt at or after paired-counter value @p deadline. @p now is a
    ///        reading of the paired clocksource taken just before; relative timers use
    ///        deadline - now. Delta never exceeds max_delta_ticks().
    virtual void arm(uint64_t deadline, uint64_t now) noexcept = 0;
    /// @brief Stop the timer and drop any pending interrupt.
    virtual void disarm() noexcept = 0;
    /// @brief Make the timer interrupt pending immediately (software trigger).
    virtual void trigger() noexcept = 0;
    /// @brief Clear the interrupt condition; called first in on_interrupt().
    virtual void acknowledge() noexcept = 0;
    [[nodiscard]] virtual uint64_t max_delta_ticks() const noexcept = 0;

protected:
    ~compare_timer() = default;
};

class compare_clockevent final : public clockevent::clockevent_device
{
public:
    /// @param source Paired clocksource (must run at the binding's rate); outlives this object.
    /// @param timer Hardware binding; outlives this object.
    /// @param lock Masks on_interrupt() while program()/cancel() update state.
    /// @param features Typically oneshot (| absolute for true compare registers).
    compare_clockevent(const ::chronos::clocksource::clocksource& source, compare_timer& timer,
                       core::lock_interface& lock,
                       clockevent::clockevent_features features = clockevent::clockevent_features::oneshot,
                       nanoseconds wakeup_latency = nanoseconds{0}) noexcept
        : m_source(source)
        , m_timer(timer)
        , m_lock(lock)
    {
        m_info.source_frequency_hz = source.info().frequency_hz;
        m_info.features = features;
        m_info.min_delta_ticks = 1U;
        m_info.max_delta_ticks = timer.max_delta_ticks();
        m_info.wakeup_latency = wakeup_latency;
    }

    compare_clockevent(const compare_clockevent&) = delete;
    compare_clockevent& operator=(const compare_clockevent&) = delete;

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
        core::scoped_lock g(m_lock);
        const uint64_t now = m_source.read();
        if (deadline.value > now && deadline.value - now > m_info.max_delta_ticks)
        {
            return errc::out_of_range;
        }
        m_deadline = deadline.value;
        m_armed = true;
        arm_locked(now);
        return errc::ok;
    }

    void cancel() noexcept override
    {
        core::scoped_lock g(m_lock);
        m_armed = false;
        m_timer.disarm();
    }

    /// @brief Timer ISR entry point.
    void on_interrupt() noexcept
    {
        m_timer.acknowledge();
        if (!m_armed)
        {
            return;
        }
        const uint64_t now = m_source.read();
        if (now < m_deadline)
        {
            ++m_early;
            arm_locked(now);
            return;
        }
        m_armed = false;
        ++m_fires;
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
    [[nodiscard]] uint32_t fires() const noexcept
    {
        return m_fires;
    }
    /// @brief Interrupts that arrived before the deadline and were re-armed.
    [[nodiscard]] uint32_t early_interrupts() const noexcept
    {
        return m_early;
    }

private:
    void arm_locked(uint64_t now) noexcept
    {
        if (m_deadline <= now)
        {
            m_timer.trigger();
            return;
        }
        m_timer.arm(m_deadline, now);
        // The deadline may pass while the binding programs the hardware.
        if (m_source.read() >= m_deadline)
        {
            m_timer.trigger();
        }
    }

    const ::chronos::clocksource::clocksource& m_source;
    compare_timer& m_timer;
    core::lock_interface& m_lock;
    clockevent::clockevent_info m_info{};
    std::atomic<clockevent::clockevent_handler*> m_handler{nullptr};
    uint64_t m_deadline{0};
    bool m_armed{false};
    uint32_t m_fires{0};
    uint32_t m_early{0};
};

} // namespace chronos::adapters::cortex_m
