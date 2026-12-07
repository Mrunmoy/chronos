// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/threadx/threadx_adapter.hpp"

#include <cstdint>
#include <cstdlib>
#include <type_traits>

namespace chronos::adapters::threadx
{
namespace
{

using signed_ulong = std::make_signed_t<ULONG>;

void check(UINT status) noexcept
{
    if (status != TX_SUCCESS)
    {
        std::abort();
    }
}

/// Signed distance from @p now to @p tick (wrap-safe for distances under half the range).
signed_ulong until(ULONG tick, ULONG now) noexcept
{
    return static_cast<signed_ulong>(static_cast<ULONG>(tick - now));
}

char g_mutex_name[] = "chronos";

} // namespace

void interrupt_lock::lock() noexcept
{
    m_saved = tx_interrupt_control(TX_INT_DISABLE);
}

void interrupt_lock::unlock() noexcept
{
    static_cast<void>(tx_interrupt_control(m_saved));
}

mutex_lock::mutex_lock() noexcept
{
    check(tx_mutex_create(&m_mutex, g_mutex_name, TX_INHERIT));
}

mutex_lock::~mutex_lock()
{
    static_cast<void>(tx_mutex_delete(&m_mutex));
}

void mutex_lock::lock() noexcept
{
    check(tx_mutex_get(&m_mutex, TX_WAIT_FOREVER));
}

void mutex_lock::unlock() noexcept
{
    check(tx_mutex_put(&m_mutex));
}

tick_clocksource::tick_clocksource(uint32_t tolerance_ppm) noexcept
{
    m_info.frequency_hz = TX_TIMER_TICKS_PER_SECOND;
    m_info.width_bits = static_cast<uint32_t>(8U * sizeof(ULONG));
    m_info.frequency_tolerance_ppm = tolerance_ppm;
}

uint64_t tick_clocksource::read() const noexcept
{
    return static_cast<uint64_t>(tx_time_get()) & m_info.mask();
}

const ::chronos::clocksource::clocksource_info& tick_clocksource::info() const noexcept
{
    return m_info;
}

update_loop::update_loop(timekeeping::timekeeper& tk, ULONG update_period_ticks) noexcept
    : m_tk(tk)
    , m_period(update_period_ticks)
{
    if (m_period == 0U)
    {
        const auto half_ns = static_cast<uint64_t>(tk.config().max_update_interval.count() / 2);
        const uint64_t ticks = (half_ns * TX_TIMER_TICKS_PER_SECOND) / 1'000'000'000U;
        m_period = static_cast<ULONG>((ticks == 0U) ? 1U : ticks);
    }
}

void update_loop::run(const std::atomic<bool>& stop) noexcept
{
    ULONG due = tx_time_get() + m_period;
    while (!stop.load(std::memory_order_acquire))
    {
        const signed_ulong wait = until(due, tx_time_get());
        if (wait > 0)
        {
            static_cast<void>(tx_thread_sleep(static_cast<ULONG>(wait)));
        }
        m_tk.update();
        m_updates.fetch_add(1U, std::memory_order_relaxed);
        due += m_period;
        // After a long stall, resynchronise instead of running a burst of catch-up updates.
        const ULONG now = tx_time_get();
        if (until(due, now) <= 0)
        {
            due = now + m_period;
        }
    }
}

} // namespace chronos::adapters::threadx
