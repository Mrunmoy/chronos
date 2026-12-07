// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file tickless.hpp
/// @brief Glue between a timer queue, a time-to-ticks mapping and a clockevent device.
///
/// Header-only and templated on the mapping, so chronos::timers stays core-only and this target
/// (chronos::timers_tickless) needs only the clockevent interface. timekeeping::timekeeper
/// satisfies every concept here; a simulator or a bespoke timebase can stand in for it.
///
/// Typical integration (no timer callback ever runs in interrupt context):
/// @code
///   tickless_wakeup wake;                       // the ISR only sets a flag
///   device.set_handler(&wake);
///   tickless_service svc(queue, timekeeper, device);
///   for (;;) {
///       const auto r = svc.service(budget);     // resync realtime, dispatch, re-arm
///       if (!r.dispatch.more && !wake.consume()) wait_for_interrupt();
///   }
/// @endcode
///
/// "Never early": the device is programmed with mapper.ticks_for(target), which rounds up, and a
/// timer only fires once the caller's monotonic now reaches its deadline. A wake-up that comes
/// before the next deadline (device range clamp, mapper clamp) only re-arms.

#pragma once

#include "chronos/clockevent/clockevent.hpp"
#include "chronos/core/arithmetic.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"
#include "chronos/timers/timer_queue.hpp"

#include <atomic>
#include <concepts>
#include <cstdint>

namespace chronos::timers
{

// ── concepts ────────────────────────────────────────────────────

/// @brief Maps a monotonic instant onto the paired counter, rounding up; `clamped` set when the
///        instant was beyond the mapping's horizon (timekeeper::ticks_for()).
template <typename M>
concept tick_mapper = requires(const M& m, monotonic_time t) {
    { m.ticks_for(t).value } -> std::convertible_to<ticks>;
    { m.ticks_for(t).clamped } -> std::convertible_to<bool>;
};

/// @brief Source of offs_real and its step generation (timekeeper).
template <typename C>
concept realtime_source = requires(const C& c, monotonic_time t) {
    { c.to_realtime(t) } -> std::same_as<realtime_time>;
    { c.realtime_generation() } -> std::convertible_to<uint32_t>;
};

template <typename C>
concept tickless_clock = tick_mapper<C> && realtime_source<C> && requires(const C& c) {
    { c.monotonic_now() } -> std::same_as<monotonic_time>;
};

// ── realtime resynchronisation ──────────────────────────────────

/// @brief Push the clock's current offs_real and generation into @p queue.
///
/// Reads generation, offset, generation and retries on a concurrent step.
/// @return errc::retry if no consistent pair was read within @p attempts.
template <typename Queue, realtime_source Clock>
[[nodiscard]] errc sync_realtime(Queue& queue, const Clock& clock, uint32_t attempts = 4) noexcept
{
    for (uint32_t i = 0; i < attempts; ++i)
    {
        const auto before = static_cast<uint32_t>(clock.realtime_generation());
        const nanoseconds offs = clock.to_realtime(monotonic_time{}).time_since_epoch();
        if (static_cast<uint32_t>(clock.realtime_generation()) == before)
        {
            queue.set_realtime_offset(offs, before);
            return errc::ok;
        }
    }
    return errc::retry;
}

// ── device programming ──────────────────────────────────────────

struct tickless_config
{
    /// Rate margin applied when converting the device's tick limits to nanoseconds. Must cover
    /// the mapper's largest frequency adjustment (timekeeper default 500 ppm).
    uint32_t rate_margin_ppm{1000};
    /// Device programming attempts per call (each retry moves the target later or closer).
    uint32_t attempts{3};
};

enum class program_state : uint8_t
{
    idle,    ///< Nothing armed; device cancelled.
    armed,   ///< Device armed for the next deadline.
    clamped, ///< Device armed for an intermediate wake-up before the deadline; re-arm then.
    failed,  ///< Device refused every attempt (status says why).
};

struct program_result
{
    program_state state{program_state::idle};
    errc status{errc::ok};
    monotonic_time target{}; ///< Monotonic instant the device was programmed for.
    ticks deadline{};        ///< Counter value programmed.
};

/// @brief Programs a clockevent device for a queue's next deadline.
template <tick_mapper Mapper>
class tickless_programmer
{
public:
    /// @param device, mapper Must outlive the programmer.
    tickless_programmer(clockevent::clockevent_device& device, const Mapper& mapper,
                        const tickless_config& config = {}) noexcept
        : m_device(device)
        , m_mapper(mapper)
        , m_attempts(config.attempts == 0U ? 1U : config.attempts)
    {
        const clockevent::clockevent_info& info = device.info();
        const uint64_t hz = info.source_frequency_hz;
        const uint64_t margin = config.rate_margin_ppm;
        const auto max_ns = core::ticks_to_ns(info.max_delta_ticks, hz, rounding::toward_zero);
        if (max_ns.has_value())
        {
            const uint64_t v = max_ns.value();
            const uint64_t shrink = v / 1'000'000U * margin + 1U;
            m_max_ahead_ns = v > shrink ? clamp_i64(v - shrink) : 0;
        }
        const auto min_ns = core::ticks_to_ns(info.min_delta_ticks, hz, rounding::up);
        if (min_ns.has_value())
        {
            const uint64_t v = min_ns.value();
            m_min_ahead_ns = clamp_i64(v + v / 1'000'000U * margin + 1U);
        }
    }

    tickless_programmer(const tickless_programmer&) = delete;
    tickless_programmer& operator=(const tickless_programmer&) = delete;

    /// @brief Arm the device for @p deadline (queue.peek_next_deadline(); the queue's
    ///        k_no_deadline sentinel cancels the device). @p now is the current monotonic time.
    [[nodiscard]] program_result program(monotonic_time deadline, monotonic_time now) noexcept
    {
        program_result r{};
        const int64_t d = deadline.time_since_epoch().count();
        if (d == INT64_MAX)
        {
            m_device.cancel();
            return r;
        }
        const int64_t n = now.time_since_epoch().count();
        int64_t target = d;
        bool clamped = false;
        if (m_max_ahead_ns > 0 && d > n &&
            static_cast<uint64_t>(d) - static_cast<uint64_t>(n) >
                static_cast<uint64_t>(m_max_ahead_ns))
        {
            target = n + m_max_ahead_ns;
            clamped = true;
        }
        for (uint32_t attempt = 0; attempt < m_attempts; ++attempt)
        {
            const auto td = m_mapper.ticks_for(monotonic_time{nanoseconds{target}});
            r.status = m_device.program(static_cast<ticks>(td.value));
            r.target = monotonic_time{nanoseconds{target}};
            r.deadline = static_cast<ticks>(td.value);
            if (r.status == errc::ok)
            {
                r.state = (clamped || static_cast<bool>(td.clamped)) ? program_state::clamped
                                                                     : program_state::armed;
                return r;
            }
            if (r.status != errc::out_of_range)
            {
                break;
            }
            // Too close for the device: move later (never earlier), allowing for time spent.
            // Otherwise too far despite the margin: halve the distance and wake early to re-arm.
            int64_t ahead = 0;
            if (core::sub_overflows(target, n, ahead))
            {
                ahead = target > n ? INT64_MAX : INT64_MIN;
            }
            const int64_t min_ahead = m_min_ahead_ns * static_cast<int64_t>(attempt + 2U);
            if (ahead < min_ahead)
            {
                target = sat_add(n, min_ahead);
            }
            else
            {
                target = n + ahead / 2;
                clamped = true;
            }
        }
        r.state = program_state::failed;
        return r;
    }

    void disarm() noexcept
    {
        m_device.cancel();
    }

    /// @brief Furthest target programmed ahead of now (device max_delta less the rate margin).
    [[nodiscard]] nanoseconds max_ahead() const noexcept
    {
        return nanoseconds{m_max_ahead_ns};
    }

    /// @brief Smallest distance a too-close target is pushed to on retry.
    [[nodiscard]] nanoseconds min_ahead() const noexcept
    {
        return nanoseconds{m_min_ahead_ns};
    }

private:
    [[nodiscard]] static int64_t clamp_i64(uint64_t v) noexcept
    {
        return v > static_cast<uint64_t>(INT64_MAX) ? INT64_MAX : static_cast<int64_t>(v);
    }

    [[nodiscard]] static int64_t sat_add(int64_t a, int64_t b) noexcept
    {
        int64_t out = 0;
        return core::add_overflows(a, b, out) ? INT64_MAX : out;
    }

    clockevent::clockevent_device& m_device;
    const Mapper& m_mapper;
    uint32_t m_attempts;
    int64_t m_max_ahead_ns{0}; ///< 0: no device clamp (unknown frequency).
    int64_t m_min_ahead_ns{1};
};

// ── interrupt side ──────────────────────────────────────────────

/// @brief clockevent handler that only records the wake-up (safe in ISR context).
class tickless_wakeup final : public clockevent::clockevent_handler
{
public:
    void on_clockevent(ticks /*now*/) noexcept override
    {
        m_count.fetch_add(1U, std::memory_order_relaxed);
        m_pending.store(true, std::memory_order_release);
    }

    /// @brief Return and clear the pending flag (event-loop side).
    [[nodiscard]] bool consume() noexcept
    {
        return m_pending.exchange(false, std::memory_order_acq_rel);
    }

    [[nodiscard]] uint64_t count() const noexcept
    {
        return m_count.load(std::memory_order_relaxed);
    }

private:
    std::atomic<bool> m_pending{false};
    std::atomic<uint64_t> m_count{0};
};

// ── event-loop service ──────────────────────────────────────────

struct service_result
{
    dispatch_result dispatch{};
    program_result program{};
    errc realtime{errc::ok}; ///< Outcome of the realtime resync (errc::retry on a racing step).
};

/// @brief One event-loop step: resync realtime when its generation changed, dispatch expired
///        timers through their callbacks, and re-arm the device.
///
/// Thread context only (it runs callbacks). With dispatch.more set, call again before sleeping.
template <typename Queue, tickless_clock Clock>
class tickless_service
{
public:
    tickless_service(Queue& queue, const Clock& clock, clockevent::clockevent_device& device,
                     const tickless_config& config = {}) noexcept
        : m_queue(queue)
        , m_clock(clock)
        , m_programmer(device, clock, config)
    {
    }

    [[nodiscard]] service_result service(uint32_t budget) noexcept
    {
        service_result r{};
        const auto gen = static_cast<uint32_t>(m_clock.realtime_generation());
        if (!m_synced || gen != m_queue.realtime_generation())
        {
            r.realtime = sync_realtime(m_queue, m_clock);
            m_synced = r.realtime == errc::ok;
        }
        r.dispatch = m_queue.process_expired(m_clock.monotonic_now(), budget);
        r.program = m_programmer.program(m_queue.peek_next_deadline(), m_clock.monotonic_now());
        return r;
    }

    [[nodiscard]] tickless_programmer<Clock>& programmer() noexcept
    {
        return m_programmer;
    }

private:
    Queue& m_queue;
    const Clock& m_clock;
    tickless_programmer<Clock> m_programmer;
    bool m_synced{false};
};

} // namespace chronos::timers
