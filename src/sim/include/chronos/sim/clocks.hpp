// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clocks.hpp
/// @brief Simulated clocks for nodes that need a time view without a timekeeper: a free-running
///        oscillator-derived clock (e.g. a NIC hardware clock) and a reference clock that follows
///        simulated true time with injectable faults (offset steps, rate error, leap seconds).

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/status.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/oscillator.hpp"

#include <cstdint>

namespace chronos::sim
{

/// @brief A clock that can be sampled at any instant up to the engine's current time
///        (hardware timestamp units latch the clock at the packet's wire time).
class timestamp_clock
{
public:
    /// @brief Clock reading (nanoseconds in the clock's own domain) at true time @p t.
    [[nodiscard]] virtual nanoseconds stamp_at(true_time t) = 0;

protected:
    ~timestamp_clock() = default;
};

/// @brief Free-running clock = oscillator ticks converted at the nominal rate, plus an offset.
///
/// As a clock_reader, monotonic and realtime both read this value (realtime adds
/// realtime_offset); quality() returns the configured record.
class oscillator_clock final : public core::clock_reader, public timestamp_clock
{
public:
    oscillator_clock(engine& eng, oscillator& osc, nanoseconds offset = nanoseconds{0}) noexcept
        : m_engine(eng)
        , m_osc(osc)
        , m_offset(offset)
    {
    }

    [[nodiscard]] nanoseconds stamp_at(true_time t) override
    {
        return nanoseconds{m_osc.nominal_ns_at(t)} + m_offset;
    }
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        return monotonic_time{nanoseconds{m_osc.nominal_ns_at(m_engine.now())} + m_offset};
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return to_realtime(monotonic_now());
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch() + m_realtime_offset};
    }
    [[nodiscard]] clock_quality quality() const noexcept override
    {
        return m_quality;
    }

    void set_realtime_offset(nanoseconds offset) noexcept
    {
        m_realtime_offset = offset;
    }
    void set_quality(const clock_quality& q) noexcept
    {
        m_quality = q;
    }

private:
    engine& m_engine;
    oscillator& m_osc;
    nanoseconds m_offset;
    nanoseconds m_realtime_offset{0};
    clock_quality m_quality{};
};

struct reference_clock_config
{
    /// UTC (POSIX realtime) at true time zero.
    realtime_time utc_at_start{};
    int16_t tai_minus_utc_s{37};
    clock_quality quality{sync_state::synchronised,
                          trust_level::local_authority,
                          leap_indicator::none,
                          0, // primary reference
                          nanoseconds{0},
                          nanoseconds{0},
                          true,
                          37};
};

/// @brief Reference ("true time") clock for server or grandmaster nodes, with fault injection.
///
/// monotonic_now() is true time. realtime_now() = utc_at_start + true time + offset(t), where
/// offset(t) changes only through scheduled faults:
/// * schedule_step(at, delta): the reference jumps by delta (faulty or reset server);
/// * schedule_rate_error(at, ppb): from @p at the reference gains ppb * elapsed / 1e9
///   (integer, truncated toward zero) until the next rate change;
/// * schedule_leap(announce, at, kind): leap indicator = kind from @p announce; at @p at an
///   inserted second makes realtime step back by 1 s (POSIX repeats the second) and TAI-UTC
///   grows by one, a deleted second makes it step forward by 1 s; the indicator then clears.
///   Callers choose @p at so that UTC is at the end of a day; nothing here enforces it.
/// * schedule_quality(at, q): replace the advertised quality record.
///
/// Faults are applied as engine events, so they take effect in event order at their instants.
class reference_clock final : public core::clock_reader, public timestamp_clock
{
public:
    reference_clock(engine& eng, const reference_clock_config& config = {}) noexcept;

    reference_clock(const reference_clock&) = delete;
    reference_clock& operator=(const reference_clock&) = delete;

    // ── clock_reader ────────────────────────────────────────────

    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        return monotonic_time{m_engine.now().time_since_epoch()};
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override;
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override;
    [[nodiscard]] clock_quality quality() const noexcept override;

    /// @brief Realtime at true time @p t (<= now) under the offsets in force now.
    [[nodiscard]] nanoseconds stamp_at(true_time t) override;

    // ── fault injection ─────────────────────────────────────────

    void schedule_step(true_time at, nanoseconds delta);
    void schedule_rate_error(true_time at, int64_t ppb);
    void schedule_leap(true_time announce, true_time at, leap_indicator kind);
    void schedule_quality(true_time at, const clock_quality& q);

    /// @brief Current offset of realtime from the ideal UTC timeline (faults only; excludes
    ///        leap seconds, which are part of UTC).
    [[nodiscard]] nanoseconds fault_offset() const noexcept;

    [[nodiscard]] int16_t tai_minus_utc() const noexcept
    {
        return m_tai_minus_utc;
    }

private:
    [[nodiscard]] int64_t rate_term(int64_t t_ns) const noexcept;
    void fold_rate() noexcept;

    engine& m_engine;
    reference_clock_config m_config;
    int64_t m_step_offset{0};
    int64_t m_leap_offset{0};
    int64_t m_rate_ppb{0};
    int64_t m_rate_since{0};
    int16_t m_tai_minus_utc;
    leap_indicator m_leap{leap_indicator::none};
    clock_quality m_quality;
};

} // namespace chronos::sim
