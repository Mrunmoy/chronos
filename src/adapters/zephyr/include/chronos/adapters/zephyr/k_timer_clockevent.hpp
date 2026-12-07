// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file k_timer_clockevent.hpp
/// @brief One-shot clockevent over Zephyr k_timer, paired with @ref cycle_clocksource.
///
/// Deadlines are absolute cycle counts from the paired clocksource. The timer is armed with a
/// relative k_timeout derived from (deadline - now). Expiry runs in the system workqueue /
/// timer ISR context (Zephyr's timer thread on native_sim); that is the clockevent "interrupt
/// context" for this adapter. program()/cancel()/set_handler must not race from another thread
/// without external synchronisation (same contract as the Linux timerfd adapter's dispatch
/// thread, except set_handler is a plain store here — native_sim smoke is single-threaded).

#pragma once

#include "chronos/adapters/zephyr/cycle_clocksource.hpp"
#include "chronos/clockevent/clockevent.hpp"

#include <zephyr/kernel.h>

#include <cstdint>

namespace chronos::adapters::zephyr_rtos
{

struct k_timer_clockevent_stats
{
    uint64_t fires{0};
    uint64_t cancelled{0};
    uint64_t programmed{0};
};

class k_timer_clockevent final : public clockevent::clockevent_device
{
public:
    /// @param source Paired cycle clocksource; must outlive this object.
    explicit k_timer_clockevent(const cycle_clocksource& source) noexcept;
    ~k_timer_clockevent();

    k_timer_clockevent(const k_timer_clockevent&) = delete;
    k_timer_clockevent& operator=(const k_timer_clockevent&) = delete;

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override;
    void set_handler(clockevent::clockevent_handler* handler) noexcept override;
    [[nodiscard]] errc program(ticks deadline) noexcept override;
    void cancel() noexcept override;

    [[nodiscard]] bool armed() const noexcept
    {
        return m_armed;
    }
    [[nodiscard]] k_timer_clockevent_stats stats() const noexcept
    {
        return m_stats;
    }

private:
    static void on_expiry(struct k_timer* timer);
    void fire() noexcept;

    const cycle_clocksource& m_source;
    clockevent::clockevent_info m_info{};
    clockevent::clockevent_handler* m_handler{nullptr};
    struct k_timer m_timer{};
    uint64_t m_deadline{0};
    bool m_armed{false};
    k_timer_clockevent_stats m_stats{};
};

} // namespace chronos::adapters::zephyr_rtos
