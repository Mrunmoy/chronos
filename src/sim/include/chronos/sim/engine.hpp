// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file engine.hpp
/// @brief Discrete-event virtual-time engine for deterministic simulation.
///
/// This is accelerated numerical simulation: virtual time advances only when the engine runs
/// an event, never with the wall clock. Thirty simulated days may take seconds of host time and
/// say nothing about wall-clock endurance (thread scheduling, real interrupt timing, thermal or
/// memory behaviour of a long-running process).
///
/// Ordering: events run in increasing (time, priority, insertion sequence). Two events at the
/// same instant and priority run in the order they were scheduled, so a run is a pure function
/// of its inputs and seeds.
///
/// Threading: single-threaded. Every simulation object driven by one engine must be used from
/// the thread that runs the engine.

#pragma once

#include "chronos/core/time.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <tuple>
#include <unordered_map>

namespace chronos::sim
{

/// @brief Clock domain of simulated true time (the ideal timescale every node is measured
///        against). Its epoch is the start of the simulation.
struct true_domain : domain<true_domain, true>
{
};

/// @brief Instant of simulated true time, int64 nanoseconds since simulation start.
using true_time = time_point<true_domain>;

/// @brief Identifier of a scheduled event; 0 is never issued.
using event_id = uint64_t;

/// @brief Abort the process with a message when a simulation precondition is violated.
///        Simulation misuse is a test-harness bug, so it is fatal rather than reported.
[[noreturn]] void fatal(const char* message) noexcept;

class engine
{
public:
    using callback = std::function<void()>;

    /// Default priority. Lower values run first among events at the same instant.
    static constexpr int k_default_priority = 0;

    // ── construction ────────────────────────────────────────────

    explicit engine(true_time start = true_time{}) noexcept;

    engine(const engine&) = delete;
    engine& operator=(const engine&) = delete;

    // ── time ────────────────────────────────────────────────────

    [[nodiscard]] true_time now() const noexcept
    {
        return m_now;
    }

    // ── scheduling ──────────────────────────────────────────────

    /// @brief Run @p fn at @p at. Fatal if @p at is earlier than now().
    event_id schedule_at(true_time at, callback fn, int priority = k_default_priority);

    /// @brief Run @p fn after @p delay (>= 0) from now().
    event_id schedule_after(nanoseconds delay, callback fn, int priority = k_default_priority);

    /// @brief Run @p fn at @p first and then every @p period (> 0) until cancelled. The returned
    ///        id stays valid for every repetition.
    event_id schedule_periodic(true_time first, nanoseconds period, callback fn,
                               int priority = k_default_priority);

    /// @brief Remove a pending event (or stop a periodic one, also from inside its callback).
    /// @return true when the event was pending.
    bool cancel(event_id id) noexcept;

    [[nodiscard]] bool pending(event_id id) const noexcept;

    // ── running ─────────────────────────────────────────────────

    /// @brief Run the earliest event. @return false when the queue is empty.
    bool step();

    /// @brief Run every event with time <= @p until, then set now() to @p until.
    /// @return Number of events run. Stops early (leaving now() at the last event) when stop()
    ///         is requested by a callback.
    std::size_t run_until(true_time until);

    /// @brief run_until(now() + @p duration).
    std::size_t run_for(nanoseconds duration);

    /// @brief Run until the queue is empty or @p max_events have run.
    std::size_t run_all(std::size_t max_events);

    /// @brief Ask run_until()/run_all() to return after the current event.
    void stop() noexcept
    {
        m_stop = true;
    }

    // ── inspection ──────────────────────────────────────────────

    [[nodiscard]] std::size_t queued() const noexcept
    {
        return m_queue.size();
    }

    /// @brief Time of the earliest pending event, or true_time::max() when idle.
    [[nodiscard]] true_time next_event_time() const noexcept;

    [[nodiscard]] uint64_t events_run() const noexcept
    {
        return m_events_run;
    }

private:
    struct key
    {
        int64_t time_ns;
        int priority;
        uint64_t sequence;

        [[nodiscard]] bool operator<(const key& o) const noexcept
        {
            return std::tie(time_ns, priority, sequence) <
                   std::tie(o.time_ns, o.priority, o.sequence);
        }
    };

    struct entry
    {
        event_id id;
        nanoseconds period; // zero for one-shot events
        callback fn;
    };

    void insert(event_id id, true_time at, int priority, nanoseconds period, callback fn);

    true_time m_now;
    uint64_t m_sequence{0};
    event_id m_next_id{1};
    uint64_t m_events_run{0};
    bool m_stop{false};
    event_id m_running{0};
    bool m_running_cancelled{false};
    std::map<key, entry> m_queue;
    std::unordered_map<event_id, key> m_index;
};

} // namespace chronos::sim
