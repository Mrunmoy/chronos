// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sim_clocksource.hpp
/// @brief Simulated hardware counter driven by an @ref oscillator and the engine's true time.
///
/// The counter value at true time t is quantise(osc.ticks_at(t)) masked to width_bits, where
/// quantise rounds down to a multiple of quantum_ticks (a register whose low bits do not move,
/// e.g. a prescaled or coarse timer). A down-counting register is presented by raw_register()
/// as mask - value and normalised back by read(), as a driver would.
///
/// read() models access cost: the counter is sampled read_latency (+ uniform jitter) after the
/// engine's current instant, without advancing virtual time. Samples never go backwards: a
/// jittered read is clamped to the previous read's sample instant.
///
/// Single-threaded like the engine; read() is not safe for concurrent use.

#pragma once

#include "chronos/clocksource/clocksource.hpp"
#include "chronos/clocksource/counter_extender.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/random.hpp"

#include <cstdint>
#include <functional>

namespace chronos::sim
{

struct sim_clocksource_config
{
    uint32_t width_bits{32}; ///< 1..64
    ::chronos::clocksource::count_direction direction{::chronos::clocksource::count_direction::up};
    ::chronos::clocksource::clocksource_flags flags{
        ::chronos::clocksource::clocksource_flags::stable};
    uint32_t frequency_tolerance_ppm{100};
    nanoseconds read_latency{0}; ///< Sample point after the read call.
    nanoseconds read_jitter{0};  ///< Additional uniform [0, read_jitter] sample delay.
    uint64_t quantum_ticks{1};   ///< Visible counter granularity (>= 1).
    uint64_t seed{0};            ///< Read-jitter stream.
};

class sim_clocksource final : public clocksource::clocksource
{
public:
    // ── construction ────────────────────────────────────────────

    /// @param eng Engine providing true time; must outlive this object.
    /// @param osc Oscillator driving the counter; must outlive this object.
    sim_clocksource(engine& eng, oscillator& osc, const sim_clocksource_config& config);

    sim_clocksource(const sim_clocksource&) = delete;
    sim_clocksource& operator=(const sim_clocksource&) = delete;

    // ── clocksource ─────────────────────────────────────────────

    [[nodiscard]] uint64_t read() const noexcept override;
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

    // ── simulation side ─────────────────────────────────────────

    /// @brief Register contents at the current instant as the hardware presents them
    ///        (down-counting when so configured), with no read latency.
    [[nodiscard]] uint64_t raw_register() const;

    /// @brief Unmasked quantised count at @p t (the "true" extended counter).
    [[nodiscard]] uint64_t extended_at(true_time t) const;

    /// @brief Masked count at @p t, as read() would return with zero latency.
    [[nodiscard]] uint64_t masked_at(true_time t) const
    {
        return extended_at(t) & m_info.mask();
    }

    /// @brief Earliest true time at which extended_at() reaches @p extended.
    [[nodiscard]] true_time time_of_extended(uint64_t extended) const;

    /// @brief Number of read() calls.
    [[nodiscard]] uint64_t reads() const noexcept
    {
        return m_reads;
    }

    [[nodiscard]] oscillator& source_oscillator() const noexcept
    {
        return m_osc;
    }

    [[nodiscard]] engine& sim_engine() const noexcept
    {
        return m_engine;
    }

private:
    engine& m_engine;
    oscillator& m_osc;
    sim_clocksource_config m_config;
    ::chronos::clocksource::clocksource_info m_info{};
    mutable rng m_rng;
    mutable uint64_t m_reads{0};
    mutable true_time m_last_sample{};
};

/// @brief Simulated narrow counter with an overflow interrupt, for
///        clocksource::overflow_extender.
///
/// At every wrap of the paired sim_clocksource (width <= 32) the pending flag is set and the
/// overflow ISR is scheduled isr_latency later; the ISR runs the installed handler and then
/// clears the flag. drop_interrupts(n) makes the next n ISRs not run: the flag stays set and the
/// following ISR services both wraps at once, losing a period exactly as real hardware would.
class sim_overflow_counter final : public clocksource::overflow_counter_hw
{
public:
    sim_overflow_counter(engine& eng, sim_clocksource& source, nanoseconds isr_latency);
    ~sim_overflow_counter();

    sim_overflow_counter(const sim_overflow_counter&) = delete;
    sim_overflow_counter& operator=(const sim_overflow_counter&) = delete;

    [[nodiscard]] uint32_t read_low() const noexcept override;
    [[nodiscard]] bool overflow_pending() const noexcept override
    {
        return m_pending;
    }

    /// @brief Install the ISR body (normally overflow_extender::on_overflow) and start
    ///        generating wrap events from the current instant.
    void start(std::function<void()> isr);
    void stop() noexcept;
    void drop_interrupts(uint32_t count) noexcept
    {
        m_drop += count;
    }

    [[nodiscard]] uint64_t wraps() const noexcept
    {
        return m_wraps;
    }
    [[nodiscard]] uint64_t serviced() const noexcept
    {
        return m_serviced;
    }

private:
    void schedule_wrap();

    engine& m_engine;
    sim_clocksource& m_source;
    nanoseconds m_latency;
    std::function<void()> m_isr;
    uint64_t m_next_wrap{0};
    event_id m_wrap_event{0};
    event_id m_isr_event{0};
    uint32_t m_drop{0};
    bool m_pending{false};
    uint64_t m_wraps{0};
    uint64_t m_serviced{0};
};

} // namespace chronos::sim
