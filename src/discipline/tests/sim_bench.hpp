// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file sim_bench.hpp
/// @brief Deterministic test bench: a real timekeeper on a virtual oscillator, a discipline
///        engine, and synthetic references with seeded noise. Test-only (uses floating point
///        and std::function freely).

#pragma once

#include "chronos/core/lock.hpp"
#include "chronos/discipline/discipline.hpp"
#include "chronos/test/manual_counter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <random>
#include <vector>

namespace chronos::discipline::test
{

using namespace std::chrono_literals;

inline constexpr int64_t k_ns = 1'000'000'000;
/// UTC at the start of every simulation (2026-01-01T00:00:00Z).
inline constexpr int64_t k_utc0 = 1'767'225'600LL * k_ns;

/// @brief Virtual oscillator + real timekeeper + discipline engine.
template <std::size_t Capacity = 4>
class sim_bench
{
public:
    struct options
    {
        uint32_t max_frequency_ppm{500};
        discipline_config cfg{};
        /// Oscillator rate error (ppb, positive = counter runs fast) as a function of true
        /// time in seconds.
        std::function<double(double)> oscillator_ppb{[](double) { return 0.0; }};
        /// Realtime starts at the Unix epoch (uninitialised) unless set.
        bool start_with_rtc{false};
        nanoseconds rtc_error{0};
    };

    explicit sim_bench(options opt)
        : m_opt(std::move(opt))
        , counter(1'000'000'000)
        , tk(counter, lock, make_tk_config(m_opt.max_frequency_ppm))
        , clock(tk)
        , disc(clock, m_opt.cfg)
    {
        counter.set(0);
        if (tk.init() != errc::ok)
        {
            std::abort();
        }
        if (m_opt.start_with_rtc)
        {
            (void)tk.set_realtime(realtime_time{nanoseconds{k_utc0} + m_opt.rtc_error});
            clock_quality q{};
            q.state = sync_state::unsynchronised;
            tk.set_quality(q);
        }
        m_init = disc.engine().init();
        m_next_service = tk.monotonic_now();
        m_last_mono = tk.monotonic_now();
    }

    [[nodiscard]] errc init_result() const
    {
        return m_init;
    }
    [[nodiscard]] discipline_engine& engine()
    {
        return disc.engine();
    }

    // ── time ────────────────────────────────────────────────────

    [[nodiscard]] int64_t true_ns() const
    {
        return m_true;
    }
    [[nodiscard]] double true_s() const
    {
        return static_cast<double>(m_true) / 1e9;
    }

    /// @brief Realtime minus true UTC (ns).
    [[nodiscard]] int64_t realtime_error() const
    {
        return tk.realtime_now().time_since_epoch().count() - (k_utc0 + m_true);
    }

    /// @brief Advance true time by @p dt_ns, keeping the timekeeper updated and checking
    ///        that monotonic never decreases or jumps.
    void advance(int64_t dt_ns)
    {
        while (dt_ns > 0)
        {
            const int64_t step = std::min<int64_t>(dt_ns, 500'000'000);
            const double ppb = m_opt.oscillator_ppb(static_cast<double>(m_true) / 1e9);
            const double ticks = static_cast<double>(step) * (1.0 + ppb * 1e-9) + m_carry;
            const auto whole = static_cast<uint64_t>(ticks);
            m_carry = ticks - static_cast<double>(whole);
            counter.advance(whole);
            tk.update();
            m_true += step;
            dt_ns -= step;
            const monotonic_time mono = tk.monotonic_now();
            const int64_t d = (mono - m_last_mono).count();
            // Rate stays within nominal +/- (oscillator error + max adjustment) + rounding.
            const double bound = static_cast<double>(step) * 1.002 + 2.0;
            if (d < 0 || static_cast<double>(d) > bound ||
                static_cast<double>(d) < static_cast<double>(step) * 0.998 - 2.0)
            {
                ++monotonic_violations;
            }
            m_last_mono = mono;
        }
    }

    /// @brief Run service() if it is due.
    void service_if_due()
    {
        if (tk.monotonic_now() >= m_next_service)
        {
            m_next_service = disc.engine().service();
            ++services;
        }
    }

    /// @brief Advance to @p until_true_ns in event order (service deadlines, samples).
    /// @param on_tick Called at every service point and every @p sample_period with the
    ///        bench; return value ignored.
    void run_until(int64_t until_true_ns, int64_t sample_period_ns,
                   const std::function<void(sim_bench&)>& on_sample,
                   const std::function<void(sim_bench&)>& on_service = {})
    {
        while (m_true < until_true_ns)
        {
            const int64_t to_service =
                std::max<int64_t>(0, (m_next_service - tk.monotonic_now()).count());
            const int64_t to_sample = std::max<int64_t>(0, m_next_sample - m_true);
            int64_t dt = std::min({to_service, to_sample, until_true_ns - m_true});
            if (dt > 0)
            {
                advance(dt);
            }
            if (m_true >= m_next_sample)
            {
                if (on_sample)
                {
                    on_sample(*this);
                }
                m_next_sample = m_true + sample_period_ns;
            }
            if (tk.monotonic_now() >= m_next_service)
            {
                service_if_due();
                if (on_service)
                {
                    on_service(*this);
                }
            }
            if (dt == 0 && m_true < m_next_sample && tk.monotonic_now() < m_next_service)
            {
                // Rounding between true and monotonic time: nudge forward.
                advance(1);
            }
        }
    }

    // ── synthetic references ────────────────────────────────────

    /// @brief Observation of true UTC by reference @p id with @p error_ns added.
    [[nodiscard]] sync::time_observation
    observation(sync::reference_id id, double error_ns, nanoseconds uncertainty,
                trust_level trust = trust_level::authenticated,
                sync::reference_kind kind = sync::reference_kind::ntp) const
    {
        sync::time_observation o{};
        o.source = id;
        o.kind = kind;
        o.trust = trust;
        o.local = tk.monotonic_now();
        o.reference = realtime_time{
            nanoseconds{k_utc0 + m_true + static_cast<int64_t>(std::llround(error_ns))}};
        o.uncertainty = uncertainty;
        o.stratum = 1;
        o.leap = leap_indicator::none;
        return o;
    }

    void deliver(const sync::time_observation& o)
    {
        disc.engine().on_observation(o);
    }

    uint64_t monotonic_violations{0};
    uint64_t services{0};

private:
    static timekeeping::timekeeper_config make_tk_config(uint32_t ppm)
    {
        timekeeping::timekeeper_config c{};
        c.max_update_interval = 1s;
        c.max_frequency_adjust_ppm = ppm;
        return c;
    }

    options m_opt;

public:
    chronos::test::manual_counter counter;
    core::null_lock lock;
    timekeeping::timekeeper tk;
    timekeeper_clock clock;
    clock_discipline<Capacity> disc;

private:
    errc m_init{errc::invalid_state};
    int64_t m_true{0};
    double m_carry{0.0};
    int64_t m_next_sample{0};
    monotonic_time m_next_service{};
    monotonic_time m_last_mono{};
};

/// @brief Simple statistics over a run.
struct error_stats
{
    std::vector<double> samples;

    void add(double v)
    {
        samples.push_back(v);
    }
    [[nodiscard]] double rms() const
    {
        double s = 0;
        for (double v : samples)
        {
            s += v * v;
        }
        return samples.empty() ? 0.0 : std::sqrt(s / static_cast<double>(samples.size()));
    }
    [[nodiscard]] double max_abs() const
    {
        double m = 0;
        for (double v : samples)
        {
            m = std::max(m, std::fabs(v));
        }
        return m;
    }
    [[nodiscard]] double mean() const
    {
        double s = 0;
        for (double v : samples)
        {
            s += v;
        }
        return samples.empty() ? 0.0 : s / static_cast<double>(samples.size());
    }
};

/// @brief Flicker-like noise: sum of octave-spaced random walks reset at their period
///        (Voss-McCartney), scaled to roughly unit variance.
class flicker_noise
{
public:
    explicit flicker_noise(uint64_t seed)
        : m_rng(seed)
    {
    }

    double next()
    {
        ++m_n;
        double sum = 0;
        for (std::size_t k = 0; k < m_rows.size(); ++k)
        {
            if ((m_n & ((uint64_t{1} << k) - 1U)) == 0U)
            {
                m_rows[k] = m_norm(m_rng);
            }
            sum += m_rows[k];
        }
        return sum / std::sqrt(static_cast<double>(m_rows.size()));
    }

private:
    std::mt19937_64 m_rng;
    std::normal_distribution<double> m_norm{0.0, 1.0};
    std::array<double, 8> m_rows{};
    uint64_t m_n{0};
};

} // namespace chronos::discipline::test
