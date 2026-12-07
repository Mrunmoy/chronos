// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timer_queue.hpp
/// @brief Bounded software timers: one-shot and periodic, monotonic and realtime-absolute
///        deadlines, generation-safe handles, caller-driven or callback dispatch.
///
/// The queue is not a scheduler and owns no thread, clock or interrupt. The integrator asks it
/// for the next deadline (to program a clockevent or bound an idle wait) and hands it the current
/// monotonic time to expire timers. Every call takes the time it needs as an argument, so the
/// queue is deterministic under injected time.
///
/// ## Storage and handles
/// Timers live in a caller-owned span of slots (static_timer_queue<N> bundles one). create()
/// allocates a slot, destroy() frees it. A handle carries the slot index and the slot's
/// generation; destroy() advances the generation, so a stale handle is rejected with errc::stale
/// and never reaches a reused slot. Generations are 32-bit and skip zero: a handle can alias a
/// reused slot only after that one slot has been destroyed 2^32 - 1 times.
///
/// ## Arming
/// A created timer is idle until armed. arm_at() takes an absolute monotonic deadline,
/// arm_after() a non-negative delay from the caller's "now", arm_at_realtime() an absolute
/// realtime (wall-clock) deadline. Arming an armed timer reschedules it (the pending expiry is
/// replaced, as POSIX timer_settime() does). A deadline already in the past expires at the next
/// dispatch. A non-zero period makes the timer periodic: subsequent expiries are at
/// deadline + k * period on the timer's own clock, with missed periods handled by the policy.
///
/// ## Realtime deadlines
/// realtime = monotonic + offs_real, where offs_real changes only when realtime steps (frequency
/// discipline moves both clocks together). The queue keeps realtime-armed timers ordered by their
/// monotonic projection (deadline - offs_real). The integrator must call set_realtime_offset()
/// after every realtime step (timekeeper::realtime_generation() changes); the queue then
/// re-projects realtime-armed timers so a forward step makes them expire earlier and a backward
/// step later. Monotonic and relative timers are never affected. Before the first call the
/// offset is zero, matching a timekeeper whose realtime has never been set.
///
/// ## Dispatch
/// Expiry is separated from execution:
/// * pop_expired() / collect_expired() hand expired events to the caller (one, or a span), who
///   executes them in any context it chooses. is_current() tells whether a handed-out event was
///   superseded (cancelled, re-armed or destroyed) since it was popped.
/// * process_expired() invokes the timer_callback given at create(), outside the lock, with a
///   per-call event budget. Timers created without a callback expire silently there (counted in
///   statistics, as POSIX SIGEV_NONE).
/// Periodic timers are re-queued at the moment they are popped, before any callback runs.
///
/// ## Callback lifetime and cancellation
/// * cancel() disarms; destroy() disarms and frees. Both report whether an expiry was still
///   pending (and so is now prevented) and whether a callback for the timer is executing.
/// * After cancel()/destroy() returns, no expiry popped later is delivered for that arming.
///   A callback already executing (callback_active) is not interrupted and the queue never
///   waits for it: the caller must not release the callback object or context until a
///   subsequent cancel() or status() reports callback_active == false (a callback may re-arm
///   its own timer, so repeat cancel() until it reports neither pending nor active).
/// * A callback may cancel, re-arm or destroy its own timer and any other timer. destroy() of a
///   timer whose callback is executing frees the handle at once; the slot is recycled only
///   after the callback returns.
/// * process_expired() is not reentrant: calling it from a callback, or concurrently from a
///   second context, returns errc::busy without dispatching. pop_expired()/collect_expired()
///   have no such restriction.
///
/// ## Concurrency and interrupt context
/// Every member function except peek_next_deadline() takes the injected writer lock, holds it
/// for a bounded time (O(log n) for the heap index; set_realtime_offset() is O(capacity log n))
/// and never calls out while holding it. Any of them may race with any other from different
/// threads. Whether they may run in an ISR is decided by the lock: with an interrupt-masking
/// lock, create/arm/cancel/destroy/status/next_deadline/pop_expired/collect_expired are
/// ISR-safe; with a mutex none are. process_expired() runs arbitrary callbacks and must never
/// be called from an ISR. peek_next_deadline() takes no lock (seqlock read): it is safe from any
/// thread or core, and from an ISR (including the clockevent handler) whenever that ISR cannot
/// preempt a queue writer on the same core, which holds when the writer lock masks interrupts.
///
/// ## Intended POSIX mapping (compat workstream)
/// * timer_create(clock, sigevent)        -> create({callback, context, policy=coalesce})
/// * timer_settime(t, 0, {v, i})           -> v == 0 ? cancel() : arm_after(now, v, i)
///   (relative CLOCK_REALTIME timers are monotonic: POSIX clock_settime() says setting the
///   clock does not affect relative timers; Linux hrtimer.c does the same conversion)
/// * timer_settime(t, TIMER_ABSTIME, ...)  -> CLOCK_MONOTONIC: arm_at(); CLOCK_REALTIME:
///   arm_at_realtime(); old value from status() before arming
/// * timer_gettime(t)                      -> status(): it_value = next_expiry - now
///   (clamped to >= 1 ns while armed), it_interval = period
/// * timer_getoverrun(t)                   -> status().last_overrun (expirations - 1 of the
///   last delivered event, saturated to DELAYTIMER_MAX by the compat layer)
/// * timer_delete(t)                       -> destroy()
/// Sources: POSIX.1-2024 (XSH timer_settime, clock_settime), Linux v6.12
/// kernel/time/hrtimer.c (__hrtimer_init) and kernel/time/posix-timers.c (overrun handling).

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/core/seqlock.hpp"
#include "chronos/core/time.hpp"
#include "chronos/timers/timer_index.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::timers
{

// ── public types ────────────────────────────────────────────────

/// @brief Identifies one created timer. Value-initialised handles are never valid.
struct timer_handle
{
    uint32_t index{0};
    uint32_t generation{0};

    [[nodiscard]] constexpr bool operator==(const timer_handle&) const noexcept = default;
};

/// @brief What a periodic timer does when one or more periods elapsed before it was dispatched.
///
/// With k whole periods missed (k = (now - deadline) / period):
/// * skip: one event; the k missed periods are dropped (event.missed = k) and the timer realigns
///   to the first grid point after now.
/// * catch_up: one event per period, oldest first; at most max_catch_up missed periods are
///   replayed, older ones are dropped and counted in missed.
/// * coalesce: one event representing all k + 1 expirations (event.expirations = k + 1,
///   missed = 0), realigned like skip. This is POSIX overrun semantics.
enum class periodic_policy : uint8_t
{
    skip,
    catch_up,
    coalesce,
};

/// @brief One expiry handed out by the queue.
struct expiry_event
{
    timer_handle handle{};
    void* context{nullptr};    ///< As given to create().
    monotonic_time deadline{}; ///< Scheduled expiry this event stands for (monotonic).
    monotonic_time now{};      ///< Dispatch time passed by the caller.
    nanoseconds lateness{0};   ///< now - deadline (never negative; saturates at int64 max).
    uint32_t expirations{1};   ///< Expirations represented (> 1 only for coalesce).
    uint32_t missed{0};        ///< Periods dropped by skip, or beyond the catch_up bound.
    uint32_t arm_epoch{0};     ///< Arming this event belongs to (see is_current()).
    bool periodic{false};      ///< Timer was periodic when popped.
    bool last{false};          ///< Timer is no longer armed after this event.
};

/// @brief Non-allocating callback for process_expired().
///
/// Runs in the context that calls process_expired(), never in an ISR, without the queue lock.
class timer_callback
{
public:
    virtual void on_timer(const expiry_event& event) noexcept = 0;

protected:
    ~timer_callback() = default;
};

struct timer_config
{
    timer_callback* callback{nullptr}; ///< Optional; must outlive its use (see file comment).
    void* context{nullptr};            ///< Opaque, copied into every event.
    periodic_policy policy{periodic_policy::skip};
    uint32_t max_catch_up{16}; ///< Bound on replayed periods for periodic_policy::catch_up.
};

/// @brief Outcome of cancel() and destroy().
struct cancel_result
{
    bool was_pending{false};     ///< An expiry was queued and has been prevented.
    bool callback_active{false}; ///< A callback for this timer is executing right now.
};

/// @brief Snapshot of one timer (timer_gettime / timer_getoverrun data).
struct timer_status
{
    bool armed{false};
    bool realtime{false};        ///< Armed with arm_at_realtime().
    bool callback_active{false}; ///< Its callback is executing in process_expired().
    periodic_policy policy{periodic_policy::skip};
    monotonic_time next_expiry{};    ///< Monotonic projection of the next expiry (when armed).
    realtime_time realtime_expiry{}; ///< Realtime deadline (when armed with realtime).
    nanoseconds period{0};
    uint32_t arm_epoch{0};
    uint32_t last_overrun{0}; ///< expirations - 1 of the last event delivered.
    uint64_t expirations{0};  ///< Total expirations since create().
    uint64_t missed{0};       ///< Total dropped periods since create().
    nanoseconds max_lateness{0};
};

/// @brief Bounded lateness distribution (lateness = dispatch time - scheduled deadline).
///
/// Jitter of a periodic timer shows as the spread between min and max; the histogram bucket i
/// counts samples with bit_width(lateness_ns) == i (bucket 0: exactly on time; the last bucket
/// also takes everything larger).
struct lateness_stats
{
    static constexpr std::size_t k_buckets = 32;

    uint64_t samples{0};
    nanoseconds min{nanoseconds::max()};
    nanoseconds max{0};
    uint64_t sum_ns{0}; ///< Saturating.
    std::array<uint64_t, k_buckets> histogram{};

    [[nodiscard]] nanoseconds mean() const noexcept
    {
        return samples == 0U ? nanoseconds{0} : nanoseconds{static_cast<int64_t>(sum_ns / samples)};
    }
};

struct timer_stats
{
    uint32_t capacity{0};
    uint32_t allocated{0}; ///< Created and not destroyed.
    uint32_t armed{0};
    uint32_t high_water{0}; ///< Peak of allocated.
    uint64_t creates{0};
    uint64_t exhausted{0}; ///< create() calls refused with errc::no_resources.
    uint64_t arms{0};
    uint64_t cancels{0}; ///< cancel()/destroy() calls that prevented a pending expiry.
    uint64_t destroys{0};
    uint64_t stale_handles{0};          ///< Calls rejected with errc::stale.
    uint64_t events{0};                 ///< Expiry events produced.
    uint64_t expirations{0};            ///< Expirations represented by those events.
    uint64_t missed{0};                 ///< Periods dropped.
    uint64_t callbacks{0};              ///< Callbacks invoked by process_expired().
    uint64_t realtime_reprojections{0}; ///< Timers moved by set_realtime_offset().
    lateness_stats lateness{};
};

/// @brief Result of process_expired().
struct dispatch_result
{
    errc status{errc::ok}; ///< errc::busy when called reentrantly or concurrently.
    uint32_t events{0};    ///< Events popped.
    uint32_t callbacks{0}; ///< Callbacks invoked.
    bool more{false};      ///< Budget exhausted with expired timers still queued.
};

namespace detail
{

enum class slot_state : uint8_t
{
    free,
    idle,
    armed,
    zombie, ///< Destroyed while its callback runs; recycled when the callback returns.
};

struct slot_core
{
    int64_t expires_ns{0};
    uint64_t seq{0};
    int64_t period_ns{0};
    int64_t realtime_ns{0};
    timer_callback* callback{nullptr};
    void* context{nullptr};
    uint64_t expirations{0};
    uint64_t missed{0};
    int64_t max_lateness_ns{0};
    uint32_t generation{1};
    uint32_t arm_epoch{0};
    uint32_t next_free{0};
    uint32_t max_catch_up{0};
    uint32_t last_overrun{0};
    slot_state state{slot_state::free};
    periodic_policy policy{periodic_policy::skip};
    bool realtime{false};
    bool callback_active{false};
};

} // namespace detail

/// @brief Storage for one timer. Opaque to callers; provide an array of them to the queue.
template <typename Index>
struct timer_slot : detail::slot_core
{
    typename Index::node idx{};
};

// ── queue ───────────────────────────────────────────────────────

/// @brief Timer queue over caller-owned slots, ordered by @p Index (heap_index, wheel_index or
///        list_index).
template <typename Index>
class basic_timer_queue
{
public:
    using slot = timer_slot<Index>;

    static constexpr int64_t k_no_deadline = INT64_MAX;

    /// @param slots Timer storage; must outlive the queue; size in [1, UINT32_MAX - 1].
    /// @param writer_lock Serialises every operation; must outlive the queue.
    basic_timer_queue(std::span<slot> slots, core::lock_interface& writer_lock) noexcept;

    basic_timer_queue(const basic_timer_queue&) = delete;
    basic_timer_queue& operator=(const basic_timer_queue&) = delete;

    // ── lifecycle ───────────────────────────────────────────────

    /// @return The new timer (idle); errc::no_resources when every slot is in use.
    ///         A catch_up bound of 0 behaves like skip.
    [[nodiscard]] result<timer_handle> create(const timer_config& config) noexcept;

    /// @brief Disarm and free. The handle (and every copy) becomes stale.
    [[nodiscard]] result<cancel_result> destroy(timer_handle h) noexcept;

    // ── arming ──────────────────────────────────────────────────

    /// @brief Arm (or reschedule) at absolute monotonic @p deadline; @p period 0 = one-shot.
    /// @return errc::invalid_argument for a negative period; errc::stale / invalid_argument
    ///         for a bad handle.
    [[nodiscard]] errc arm_at(timer_handle h, monotonic_time deadline,
                              nanoseconds period = nanoseconds{0}) noexcept;

    /// @brief Arm (or reschedule) at @p now + @p delay. Unaffected by realtime steps.
    /// @return errc::invalid_argument for a negative delay or period; errc::overflow.
    [[nodiscard]] errc arm_after(timer_handle h, monotonic_time now, nanoseconds delay,
                                 nanoseconds period = nanoseconds{0}) noexcept;

    /// @brief Arm (or reschedule) at absolute realtime @p deadline (POSIX CLOCK_REALTIME with
    ///        TIMER_ABSTIME); periods follow the realtime grid.
    /// @return errc::overflow if the monotonic projection does not fit.
    [[nodiscard]] errc arm_at_realtime(timer_handle h, realtime_time deadline,
                                       nanoseconds period = nanoseconds{0}) noexcept;

    /// @brief Disarm without freeing. Idempotent.
    [[nodiscard]] result<cancel_result> cancel(timer_handle h) noexcept;

    // ── realtime ────────────────────────────────────────────────

    /// @brief Record offs_real (realtime - monotonic) and its generation; re-projects every
    ///        realtime-armed timer when either changed.
    /// @return Number of timers re-projected. Timers whose projection would overflow saturate
    ///         to the int64 range.
    uint32_t set_realtime_offset(nanoseconds offs_real, uint32_t generation) noexcept;

    [[nodiscard]] uint32_t realtime_generation() const noexcept;

    // ── queries ─────────────────────────────────────────────────

    /// @return Earliest queued expiry; errc::not_found when nothing is armed.
    [[nodiscard]] result<monotonic_time> next_deadline() const noexcept;

    /// @brief Lock-free, ISR-safe read of the earliest expiry as last published by a writer;
    ///        monotonic_time{nanoseconds{k_no_deadline}} when nothing is armed.
    [[nodiscard]] monotonic_time peek_next_deadline() const noexcept;

    [[nodiscard]] result<timer_status> status(timer_handle h) const noexcept;

    /// @brief True if @p event's timer still exists and has not been re-armed, cancelled or
    ///        destroyed since the event was popped.
    [[nodiscard]] bool is_current(const expiry_event& event) const noexcept;

    [[nodiscard]] timer_stats stats() const noexcept;
    void reset_stats() noexcept;

    [[nodiscard]] uint32_t capacity() const noexcept
    {
        return m_capacity;
    }

    // ── dispatch ────────────────────────────────────────────────

    /// @brief Pop the earliest timer due at @p now into @p out.
    /// @return false when no timer is due.
    [[nodiscard]] bool pop_expired(monotonic_time now, expiry_event& out) noexcept;

    /// @brief Pop up to out.size() due timers, earliest first.
    /// @return Number of events written.
    [[nodiscard]] std::size_t collect_expired(monotonic_time now,
                                              std::span<expiry_event> out) noexcept;

    /// @brief Pop up to @p budget due timers and invoke their callbacks (outside the lock).
    [[nodiscard]] dispatch_result process_expired(monotonic_time now, uint32_t budget) noexcept;

private:
    [[nodiscard]] errc lookup(timer_handle h, uint32_t& id) noexcept;
    [[nodiscard]] errc lookup_const(timer_handle h, uint32_t& id) const noexcept;
    void enqueue(uint32_t id) noexcept;
    void dequeue(uint32_t id) noexcept;
    [[nodiscard]] errc arm_locked(uint32_t id, int64_t expires_ns, int64_t period_ns, bool realtime,
                                  int64_t realtime_ns) noexcept;
    void disarm_locked(uint32_t id, cancel_result& out) noexcept;
    void release(uint32_t id) noexcept;
    [[nodiscard]] bool pop_locked(int64_t now_ns, expiry_event& out) noexcept;
    void record(const expiry_event& e, detail::slot_core& s) noexcept;
    void publish() noexcept;

    slot* m_slots;
    uint32_t m_capacity;
    core::lock_interface& m_lock;
    mutable Index m_index{}; // min() may refresh a cache
    uint32_t m_free_head{0};
    uint64_t m_seq{0};
    int64_t m_offs_real_ns{0};
    uint32_t m_realtime_generation{0};
    uint32_t m_realtime_armed{0};
    bool m_dispatching{false};
    timer_stats m_stats{};
    // Seqlock words rather than std::atomic<int64_t>: 64-bit atomics are libcalls on 32-bit cores.
    core::seqlock<int64_t> m_next_deadline{k_no_deadline};
};

extern template class basic_timer_queue<heap_index>;
extern template class basic_timer_queue<wheel_index>;
extern template class basic_timer_queue<list_index>;

/// @brief Default index, chosen by the timers benchmark (see timer_index.hpp).
using default_index = heap_index;
using timer_queue = basic_timer_queue<default_index>;

namespace detail
{
template <std::size_t Capacity, typename Index>
struct slot_storage
{
    std::array<timer_slot<Index>, Capacity> m_storage{};
};
} // namespace detail

/// @brief Queue bundled with in-object storage for @p Capacity timers.
template <std::size_t Capacity, typename Index = default_index>
class static_timer_queue : private detail::slot_storage<Capacity, Index>,
                           public basic_timer_queue<Index>
{
public:
    static_assert(Capacity > 0U && Capacity < UINT32_MAX, "capacity out of range");

    // The storage base is constructed first, so the queue base initialises live slots.
    explicit static_timer_queue(core::lock_interface& writer_lock) noexcept
        : detail::slot_storage<Capacity, Index>()
        , basic_timer_queue<Index>(std::span<timer_slot<Index>>(this->m_storage), writer_lock)
    {
    }
};

} // namespace chronos::timers
