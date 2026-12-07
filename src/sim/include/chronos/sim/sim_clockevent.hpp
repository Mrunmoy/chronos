// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sim_clockevent.hpp
/// @brief Simulated one-shot alarm paired with a @ref sim_clocksource.
///
/// Deadline interpretation (the clockevent contract leaves the masked-counter case open; this
/// is the conservative reading, documented here and checked by tests):
/// * delta = (deadline - counter_now) mod 2^width.
/// * delta == 0 or delta > mask/2: the deadline is now or in the past; the alarm fires
///   immediately (after interrupt latency), never dropped.
/// * 0 < delta < min_delta_ticks or delta > max_delta_ticks: errc::out_of_range, nothing armed.
/// * otherwise the interrupt is raised when the counter reaches the deadline and the handler
///   runs irq_latency (+ uniform jitter) later with the counter value at handler entry.
///
/// Programming replaces any armed expiry. Missed interrupts are injected with miss_next() or a
/// per-expiry probability: the expiry is consumed and the handler is not called, which is what
/// a lost interrupt looks like to software. The handler runs as an engine event, standing in
/// for interrupt context.

#pragma once

#include "chronos/clockevent/clockevent.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/random.hpp"
#include "chronos/sim/sim_clocksource.hpp"

#include <cstdint>

namespace chronos::sim
{

struct sim_clockevent_config
{
    clockevent::clockevent_features features{clockevent::clockevent_features::oneshot |
                                             clockevent::clockevent_features::absolute};
    uint64_t min_delta_ticks{2};
    uint64_t max_delta_ticks{0}; ///< 0 selects mask/2 of the paired counter.
    nanoseconds irq_latency{0};
    nanoseconds irq_jitter{0}; ///< Additional uniform [0, irq_jitter].
    double miss_probability{0.0};
    uint64_t seed{0};
};

struct sim_clockevent_stats
{
    uint64_t programmed{0}; ///< Accepted program() calls.
    uint64_t rejected{0};   ///< program() calls refused with out_of_range.
    uint64_t immediate{0};  ///< Accepted deadlines that were already due.
    uint64_t fired{0};      ///< Handler invocations.
    uint64_t missed{0};     ///< Expiries swallowed by injection.
    uint64_t cancelled{0};  ///< Armed expiries removed by cancel() or reprogramming.
};

class sim_clockevent final : public clockevent::clockevent_device
{
public:
    sim_clockevent(engine& eng, sim_clocksource& source, const sim_clockevent_config& config);
    ~sim_clockevent();

    sim_clockevent(const sim_clockevent&) = delete;
    sim_clockevent& operator=(const sim_clockevent&) = delete;

    // ── clockevent_device ───────────────────────────────────────

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override
    {
        return m_info;
    }
    void set_handler(clockevent::clockevent_handler* handler) noexcept override
    {
        m_handler = handler;
    }
    [[nodiscard]] errc program(ticks deadline) noexcept override;
    void cancel() noexcept override;

    // ── simulation side ─────────────────────────────────────────

    /// @brief Swallow the next @p count expiries.
    void miss_next(uint32_t count) noexcept
    {
        m_miss_next += count;
    }

    [[nodiscard]] bool armed() const noexcept
    {
        return m_event != 0;
    }

    /// @brief True time at which the armed handler will run (true_time::max() if unarmed).
    [[nodiscard]] true_time handler_time() const noexcept
    {
        return armed() ? m_fire_at : true_time::max();
    }

    [[nodiscard]] const sim_clockevent_stats& stats() const noexcept
    {
        return m_stats;
    }

private:
    void arm(true_time irq_at);

    engine& m_engine;
    sim_clocksource& m_source;
    sim_clockevent_config m_config;
    clockevent::clockevent_info m_info{};
    clockevent::clockevent_handler* m_handler{nullptr};
    rng m_rng;
    event_id m_event{0};
    true_time m_fire_at{};
    uint32_t m_miss_next{0};
    sim_clockevent_stats m_stats{};
};

} // namespace chronos::sim
