// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file oscillator.hpp
/// @brief Deterministic oscillator model: maps simulated true time to accumulated phase (ticks).
///
/// Model. The fractional frequency error y(t) (0 = nominal) is the sum of
/// * a constant offset (ppm),
/// * linear aging: aging_ppm_per_day * (t / 1 day),
/// * a temperature term c1*(T - T0) + c2*(T - T0)^2 (ppm, T in degrees C) driven by a
///   piecewise-linear temperature profile T(t) (c2 ~ -0.034 ppm/C^2 models a 32.768 kHz
///   tuning-fork crystal; c1 models a linear TCXO residual),
/// * a frequency random walk with independent normal increments of standard deviation
///   random_walk_ppm_per_sqrt_s * sqrt(segment seconds) at every segment boundary,
/// * frequency steps added at exact true-time instants.
///
/// Integration. True time is cut into segments at every multiple of `segment` after the start
/// and at every frequency step. Within a segment the frequency is constant, evaluated at the
/// segment midpoint (exact for the constant and aging terms; second order in segment length for
/// temperature). y is rounded to y_q / 2^48 (y_q integer), so the phase advance over dt ns is
/// exactly f * (2^48 + y_q) * dt / (1e9 * 2^48) ticks. Phase is kept as whole ticks plus an
/// exact integer remainder over 1e9 * 2^48, with integer arithmetic only, so ticks_at(t) is a
/// pure function of t: it does not depend on the order or number of queries, never decreases,
/// equals floor(f * t / 1e9) for a perfect oscillator, and time_at_ticks() is its exact inverse.
/// Extended tick counts are modulo 2^64 (584 years at 1 GHz); inverse queries assume no wrap.
///
/// Every floating-point step uses IEEE-754 basic operations in a fixed order (see random.hpp),
/// so results are bit-identical across compilers and architectures.
///
/// Cost and history. Segments are generated lazily as later times are queried and only the
/// newest `history_segments` are retained; querying a time older than the retained history is
/// fatal.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/random.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <vector>

namespace chronos::sim
{

/// @brief One point of a piecewise-linear temperature profile.
struct temperature_point
{
    true_time at{};
    double celsius{25.0};
};

struct oscillator_config
{
    uint64_t nominal_hz{24'000'000}; ///< 1 Hz .. 10 GHz.
    double offset_ppm{0.0};
    double aging_ppm_per_day{0.0};
    double turnover_c{25.0};
    double temp_linear_ppm_per_c{0.0};
    double temp_quadratic_ppm_per_c2{0.0};
    /// Sorted by time. Empty means constant turnover_c. Held constant before the first and
    /// after the last point.
    std::vector<temperature_point> temperature{};
    double random_walk_ppm_per_sqrt_s{0.0};
    uint64_t seed{0};                             ///< Random-walk stream seed.
    nanoseconds segment{std::chrono::seconds{1}}; ///< 1 us .. 1 h.
    true_time start{};                            ///< Phase is initial_ticks at this instant.
    uint64_t initial_ticks{0};
    std::size_t history_segments{std::size_t{1} << 16U};
};

class oscillator
{
public:
    /// Fractional frequency resolution: y is stored as an integer multiple of 2^-48.
    static constexpr int k_y_fraction_bits = 48;

    // ── construction ────────────────────────────────────────────

    /// @brief Validate @p config. Fatal on an out-of-range parameter.
    explicit oscillator(const oscillator_config& config);

    oscillator(const oscillator&) = delete;
    oscillator& operator=(const oscillator&) = delete;

    // ── configuration ───────────────────────────────────────────

    /// @brief Add a frequency step of @p delta_ppm taking effect exactly at @p at.
    /// @return errc::invalid_state if segments covering @p at were already generated.
    [[nodiscard]] errc add_frequency_step(true_time at, double delta_ppm);

    // ── queries ─────────────────────────────────────────────────

    /// @brief Whole ticks elapsed (plus initial_ticks) at @p t, modulo 2^64.
    [[nodiscard]] uint64_t ticks_at(true_time t);

    /// @brief Earliest true time at which ticks_at() reaches @p target.
    /// @note @p target must not lie before the retained history.
    [[nodiscard]] true_time time_at_ticks(uint64_t target);

    /// @brief Fractional frequency error y in force at @p t (after 2^-48 rounding).
    [[nodiscard]] double frequency_error_at(true_time t);

    /// @brief Phase converted to nanoseconds at the nominal rate (floor). This is what an
    ///        ideal counter-to-time conversion of this oscillator would read.
    [[nodiscard]] int64_t nominal_ns_at(true_time t);

    [[nodiscard]] const oscillator_config& config() const noexcept
    {
        return m_config;
    }

    /// @brief Number of segments generated so far.
    [[nodiscard]] uint64_t segments_generated() const noexcept
    {
        return m_generated;
    }

private:
    static constexpr uint128 k_denominator = uint128{1'000'000'000U} << k_y_fraction_bits;

    struct segment
    {
        int64_t t0;
        int64_t t1;
        uint64_t whole0; // whole ticks at t0
        uint128 rem0;    // remainder at t0, in units of 1 / k_denominator ticks
        uint128 rate;    // f * (2^48 + y_q): remainder units per ns
        int64_t y_q;     // y * 2^48
    };

    void generate_next();
    void generate_through(int64_t t_ns);
    [[nodiscard]] const segment& find(int64_t t_ns);
    [[nodiscard]] double temperature_at(int64_t t_ns) const noexcept;
    [[nodiscard]] double y_for(int64_t t0, int64_t t1);

    oscillator_config m_config;
    double m_rw_sd;
    rng m_rng;
    double m_rw{0.0};
    double m_steps_sum{0.0};
    std::map<int64_t, double> m_steps; // true ns -> summed delta (fraction)
    std::deque<segment> m_segments;
    int64_t m_t_end{0};      // end of the generated timeline (ns)
    uint64_t m_whole_end{0}; // phase at m_t_end
    uint128 m_rem_end{0};
    uint64_t m_generated{0};
};

} // namespace chronos::sim
