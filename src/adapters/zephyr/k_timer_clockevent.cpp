// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/zephyr/k_timer_clockevent.hpp"

namespace chronos::adapters::zephyr_rtos
{
namespace
{

[[nodiscard]] k_timeout_t cycles_to_timeout(uint64_t cycles, uint64_t freq_hz) noexcept
{
    if (cycles == 0U || freq_hz == 0U)
    {
        return K_NO_WAIT;
    }
    // Convert to microseconds; clamp to avoid overflow in k_timeout packing.
    const uint64_t usec = (cycles * 1'000'000ULL) / freq_hz;
    if (usec == 0U)
    {
        return K_USEC(1);
    }
    if (usec > static_cast<uint64_t>(INT32_MAX))
    {
        return K_USEC(INT32_MAX);
    }
    return K_USEC(static_cast<int32_t>(usec));
}

} // namespace

k_timer_clockevent::k_timer_clockevent(const cycle_clocksource& source) noexcept
    : m_source(source)
{
    m_info.source_frequency_hz = source.info().frequency_hz;
    m_info.features = clockevent::clockevent_features::oneshot |
                      clockevent::clockevent_features::absolute;
    m_info.min_delta_ticks = 1;
    m_info.max_delta_ticks = source.info().frequency_hz * 3600ULL; // 1 h
    k_timer_init(&m_timer, &k_timer_clockevent::on_expiry, nullptr);
    k_timer_user_data_set(&m_timer, this);
}

k_timer_clockevent::~k_timer_clockevent()
{
    cancel();
}

const clockevent::clockevent_info& k_timer_clockevent::info() const noexcept
{
    return m_info;
}

void k_timer_clockevent::set_handler(clockevent::clockevent_handler* handler) noexcept
{
    m_handler = handler;
}

errc k_timer_clockevent::program(ticks deadline) noexcept
{
    const uint64_t now = m_source.read();
    const uint64_t freq = m_info.source_frequency_hz;
    uint64_t delta = 0;
    if (deadline.value > now)
    {
        delta = deadline.value - now;
        if (delta > m_info.max_delta_ticks)
        {
            return errc::out_of_range;
        }
        if (delta < m_info.min_delta_ticks)
        {
            delta = m_info.min_delta_ticks;
        }
    }
    m_deadline = deadline.value;
    m_armed = true;
    ++m_stats.programmed;
    k_timer_start(&m_timer, cycles_to_timeout(delta, freq), K_NO_WAIT);
    return errc::ok;
}

void k_timer_clockevent::cancel() noexcept
{
    if (m_armed)
    {
        k_timer_stop(&m_timer);
        m_armed = false;
        ++m_stats.cancelled;
    }
}

void k_timer_clockevent::on_expiry(struct k_timer* timer)
{
    auto* self = static_cast<k_timer_clockevent*>(k_timer_user_data_get(timer));
    if (self != nullptr)
    {
        self->fire();
    }
}

void k_timer_clockevent::fire() noexcept
{
    if (!m_armed)
    {
        return;
    }
    const uint64_t now = m_source.read();
    if (now < m_deadline)
    {
        // Early relative expiry: re-arm for the remainder.
        const uint64_t remain = m_deadline - now;
        k_timer_start(&m_timer, cycles_to_timeout(remain, m_info.source_frequency_hz), K_NO_WAIT);
        return;
    }
    m_armed = false;
    ++m_stats.fires;
    if (m_handler != nullptr)
    {
        m_handler->on_clockevent(ticks{now});
    }
}

} // namespace chronos::adapters::zephyr_rtos
