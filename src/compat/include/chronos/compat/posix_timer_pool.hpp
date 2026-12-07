// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file posix_timer_pool.hpp
/// @brief Bounded pool behind the chronos_timer_* C ABI (posix_timer.h).
///
/// The pool owns a timers::timer_queue and one record per queue slot; it owns no thread, clock
/// or interrupt. The integrator:
/// 1. constructs a static_posix_timer_pool<N> with a writer lock (an interrupt-masking lock
///    or an RTOS mutex; all chronos_timer_* calls take it);
/// 2. registers it with register_posix_timer_pool() and registers a clock_provider (relative
///    arming and gettime read its monotonic clock);
/// 3. drives queue() like any other timer queue with the same monotonic clock: typically a
///    timers::tickless_service, or process_expired(now, budget) from a timer task, plus
///    timers::sync_realtime() after realtime steps so absolute CLOCK_REALTIME timers move.
///
/// CHRONOS_SIGEV_CALLBACK functions run inside queue().process_expired(), in its caller's
/// context, without the queue lock; they may call any chronos_timer_* function (including on
/// their own timer). Expiries popped with pop_expired()/collect_expired() instead are handed
/// to the integrator and do not call the function. Registration follows registry.hpp rules.

#pragma once

#include "chronos/compat/posix_timer.h"
#include "chronos/compat/registry.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/timers/timer_queue.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::compat
{

/// @brief Pool over caller-owned storage; see static_posix_timer_pool for the usual form.
class posix_timer_pool
{
public:
    /// @brief Per-slot record (opaque to callers).
    struct record
    {
        /// Low 24 bits of the queue generation of the live timer; 0 while free. Published
        /// with release after the other fields are written.
        std::atomic<uint32_t> generation{0};
        clock_id clock{clock_id::monotonic};
        chronos_timer_notify_fn function{nullptr};
        void* value{nullptr};
    };

    static constexpr std::size_t k_max_capacity = 255;

    /// @param queue Timer queue; must outlive the pool and be used only through it for
    ///        create/arm/cancel/destroy.
    /// @param records One per queue slot: records.size() == queue.capacity() (else every
    ///        create fails with errc::invalid_state); at most k_max_capacity.
    posix_timer_pool(timers::timer_queue& queue, std::span<record> records) noexcept;

    posix_timer_pool(const posix_timer_pool&) = delete;
    posix_timer_pool& operator=(const posix_timer_pool&) = delete;

    /// @brief The queue to dispatch (process_expired, tickless_service, sync_realtime).
    [[nodiscard]] timers::timer_queue& queue() noexcept
    {
        return m_queue;
    }

    // ── POSIX operations (the C ABI forwards here) ───────────────
    // Errors: errc::invalid_argument (EINVAL), errc::no_resources (EAGAIN),
    // errc::unavailable (ENOSYS: no clock provider).

    [[nodiscard]] result<chronos_timer_t> create(clockid_t clock,
                                                 const chronos_sigevent* sev) noexcept;
    [[nodiscard]] errc settime(chronos_timer_t id, int flags, const chronos_itimerspec& value,
                               chronos_itimerspec* old_value) noexcept;
    [[nodiscard]] errc gettime(chronos_timer_t id, chronos_itimerspec& value) const noexcept;
    [[nodiscard]] result<int> getoverrun(chronos_timer_t id) const noexcept;
    [[nodiscard]] errc remove(chronos_timer_t id) noexcept;

private:
    class dispatcher final : public timers::timer_callback
    {
    public:
        explicit dispatcher(posix_timer_pool& pool) noexcept
            : m_pool(pool)
        {
        }
        void on_timer(const timers::expiry_event& event) noexcept override;

    private:
        posix_timer_pool& m_pool;
    };

    [[nodiscard]] errc lookup(chronos_timer_t id, timers::timer_handle& h,
                              const record*& r) const noexcept;
    [[nodiscard]] errc current_setting(timers::timer_handle h, chronos_itimerspec& out) const noexcept;

    timers::timer_queue& m_queue;
    std::span<record> m_records;
    dispatcher m_dispatcher;
};

namespace detail
{
template <std::size_t N>
struct posix_timer_storage
{
    explicit posix_timer_storage(core::lock_interface& lock) noexcept
        : m_timer_queue(lock)
    {
    }
    timers::static_timer_queue<N> m_timer_queue;
    std::array<posix_timer_pool::record, N> m_timer_records{};
};
} // namespace detail

/// @brief Pool with in-object storage for @p N timers (1..255).
template <std::size_t N>
class static_posix_timer_pool : private detail::posix_timer_storage<N>, public posix_timer_pool
{
public:
    static_assert(N > 0U && N <= posix_timer_pool::k_max_capacity, "capacity out of range");

    /// @param lock Serialises every operation; must outlive the pool.
    explicit static_posix_timer_pool(core::lock_interface& lock) noexcept
        : detail::posix_timer_storage<N>(lock)
        , posix_timer_pool(this->m_timer_queue, std::span<record>(this->m_timer_records))
    {
    }
};

// ── process-wide registration (registry.hpp rules) ──────────────

[[nodiscard]] errc register_posix_timer_pool(posix_timer_pool& pool) noexcept;
[[nodiscard]] errc unregister_posix_timer_pool(const posix_timer_pool& pool) noexcept;
[[nodiscard]] posix_timer_pool* registered_posix_timer_pool() noexcept;

} // namespace chronos::compat
