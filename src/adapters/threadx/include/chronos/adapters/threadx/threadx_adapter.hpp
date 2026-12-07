// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file threadx_adapter.hpp
/// @brief Eclipse ThreadX locks, tick clocksource and update loop.
///
/// Spec source: the public ThreadX API (common/inc/tx_api.h and the ThreadX user guide):
/// tx_interrupt_control(), tx_mutex_create/get/put with TX_INHERIT, tx_time_get() and
/// tx_thread_sleep(). No ThreadX source is copied; only the public API is called.
///
/// Required: a ThreadX kernel target that supplies tx_api.h (the integrator's port), built
/// with the same TX_TIMER_TICKS_PER_SECOND as this adapter.
///
/// Locks for timekeeping::timekeeper:
/// * @ref interrupt_lock: tx_interrupt_control(TX_INT_DISABLE). Usable from threads, timer
///   callbacks and ISRs. Single core only: while it is held, interrupts are off, so nothing can
///   re-enter the same lock object and one saved posture is enough. Not for ThreadX SMP builds,
///   where interrupt control is per core; use mutex_lock there.
/// * @ref mutex_lock: TX_MUTEX with priority inheritance. Thread context only (never ISRs,
///   timer callbacks or tx_application_define(); this includes timekeeper::init(), which takes
///   the lock). A higher-priority reader can preempt a writer inside the timekeeper's
///   write section, so such a reader must use timekeeper::try_now() (bounded retries), not now().
///
/// @ref tick_clocksource: tx_time_get() at TX_TIMER_TICKS_PER_SECOND, width 8 * sizeof(ULONG).
/// Its resolution is one tick. For a fine clocksource, use a hardware counter adapter (cortex_m,
/// aarch64) and keep ThreadX for locking and scheduling only.
///
/// @ref update_loop: the body of a thread the integrator creates. It calls timekeeper::update()
/// on an absolute tick schedule, so tx_thread_sleep() causes no cumulative drift.
///
/// Validated: Eclipse ThreadX Linux (linux/gnu) simulation port, host test (label "threadx")
/// with reader, writer and update threads at different priorities, for both locks. Not built or
/// run against a hardware port.

#pragma once

#include "chronos/clocksource/clocksource.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <tx_api.h>

#include <atomic>
#include <cstdint>

namespace chronos::adapters::threadx
{

class interrupt_lock final : public core::lock_interface
{
public:
    void lock() noexcept override;
    void unlock() noexcept override;

private:
    UINT m_saved{TX_INT_ENABLE};
};

class mutex_lock final : public core::lock_interface
{
public:
    /// @note Construct once the kernel is initialised, e.g. in tx_application_define().
    mutex_lock() noexcept;
    ~mutex_lock();

    mutex_lock(const mutex_lock&) = delete;
    mutex_lock& operator=(const mutex_lock&) = delete;

    void lock() noexcept override;
    void unlock() noexcept override;

private:
    TX_MUTEX m_mutex{};
};

/// @brief Clocksource over the ThreadX tick count.
class tick_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    explicit tick_clocksource(uint32_t tolerance_ppm = 100) noexcept;

    [[nodiscard]] uint64_t read() const noexcept override;
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override;

private:
    ::chronos::clocksource::clocksource_info m_info{};
};

/// @brief Periodic timekeeper::update() for a dedicated ThreadX thread.
class update_loop
{
public:
    /// @param update_period_ticks 0 selects half of the timekeeper's config().max_update_interval.
    explicit update_loop(timekeeping::timekeeper& tk, ULONG update_period_ticks = 0) noexcept;

    /// @brief Run until @p stop is set (checked once per period). Thread context only.
    void run(const std::atomic<bool>& stop) noexcept;

    [[nodiscard]] ULONG period_ticks() const noexcept
    {
        return m_period;
    }
    [[nodiscard]] uint32_t updates() const noexcept
    {
        return m_updates.load(std::memory_order_relaxed);
    }

private:
    timekeeping::timekeeper& m_tk;
    ULONG m_period;
    std::atomic<uint32_t> m_updates{0};
};

} // namespace chronos::adapters::threadx
