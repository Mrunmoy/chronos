// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Accelerated simulation (ctest label "stress"): a timekeeper on a simulated 32-bit counter whose
// crystal has offset, aging, a quadratic temperature curve driven by a daily temperature cycle and
// a frequency random walk, disciplined for days by the discipline engine from a noisy reference
// with an outage. Virtual time only; nothing here says anything about wall-clock endurance.
//
// Invariants checked every simulated second:
// * raw_monotonic and monotonic never decrease; monotonic rate stays within the oscillator error
//   plus the timekeeper's frequency adjustment limit;
// * whenever the published quality claims synchronised, degraded or holdover, the true realtime
//   error is within the published max_error (no accuracy beyond measured uncertainty);
// * after convergence, while the reference is present, |realtime error| stays below a bound
//   derived from the reference noise.
// A second, shorter run with the same seed must reproduce a bit-identical trace fingerprint.

#include "stress_support.hpp"

#include "chronos/discipline/discipline.hpp"
#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/random.hpp"
#include "chronos/sim/sim_clocksource.hpp"
#include "chronos/sim/timekeeper_driver.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace chronos::stress
{
namespace
{

using namespace std::chrono_literals;
using sim::true_time;

constexpr int64_t k_ns = 1'000'000'000;
constexpr int64_t k_utc0 = 1'767'225'600LL * k_ns; // 2026-01-01T00:00:00Z
constexpr int64_t k_hour = 3600LL * k_ns;

struct run_config
{
    uint64_t seed{1};
    int64_t days{7};
    int64_t outage_start_h{60}; // reference absent for outage_hours from here
    int64_t outage_hours{6};
};

struct run_result
{
    uint64_t fingerprint{0};
    uint64_t samples{0};
    uint64_t monotonic_violations{0};
    uint64_t rate_violations{0};
    uint64_t dishonest_bound{0};
    uint64_t synchronised_samples{0};
    double worst_tracking_error_ns{0.0};
    double worst_holdover_error_ns{0.0};
    double worst_bound_ratio{0.0};
    discipline::discipline_stats stats{};
    sync_state final_state{sync_state::uninitialised};
};

std::vector<sim::temperature_point> daily_cycle(int64_t days)
{
    // 15 C at 04:00, 35 C at 16:00, linear in between (a harsh indoor/outdoor enclosure).
    std::vector<sim::temperature_point> pts;
    for (int64_t d = 0; d <= days; ++d)
    {
        pts.push_back({true_time{nanoseconds{(d * 24 + 4) * k_hour}}, 15.0});
        pts.push_back({true_time{nanoseconds{(d * 24 + 16) * k_hour}}, 35.0});
    }
    return pts;
}

run_result run(const run_config& rc)
{
    sim::engine eng;
    sim::oscillator_config oc;
    oc.nominal_hz = 24'000'000;
    oc.offset_ppm = 42.0;
    oc.aging_ppm_per_day = 0.05;
    oc.turnover_c = 25.0;
    oc.temp_quadratic_ppm_per_c2 = -0.034;
    oc.temperature = daily_cycle(rc.days);
    oc.random_walk_ppm_per_sqrt_s = 0.0005;
    oc.seed = sim::derive_seed(rc.seed, 1);
    oc.segment = 1s;
    sim::oscillator osc{oc};

    sim::sim_clocksource_config cc;
    cc.width_bits = 32; // wraps every ~179 s
    cc.read_latency = 40ns; // constant: per-read jitter would let two reads at one instant go backwards
    cc.seed = sim::derive_seed(rc.seed, 2);
    sim::sim_clocksource counter{eng, osc, cc};

    timekeeping::timekeeper_config tkc;
    tkc.max_update_interval = 1s;
    tkc.max_frequency_adjust_ppm = 500;
    sim::timekeeper_driver drv{eng, counter, tkc};
    EXPECT_EQ(drv.start(500ms), errc::ok);
    timekeeping::timekeeper& tk = drv.tk();
    // Realtime seeded from an RTC that is 2.5 s off.
    EXPECT_EQ(tk.set_realtime(realtime_time{nanoseconds{k_utc0 + 2'500'000'000LL}}), errc::ok);

    discipline::timekeeper_clock clock{tk};
    discipline::discipline_config cfg;
    cfg.time_constant_s = 32;
    cfg.target_max_error = 1ms;
    cfg.holdover_max_duration = 12h;
    cfg.holdover_max_error = 500ms;
    cfg.aging_per_hour = frequency_offset::from_ppb(400); // covers the temperature slope
    discipline::clock_discipline<2> disc{clock, cfg};
    discipline::discipline_engine& de = disc.engine();
    EXPECT_EQ(de.init(), errc::ok);

    sim::rng noise{rc.seed, 3};
    constexpr double k_noise_sd_ns = 20'000.0;
    const int64_t outage_from = rc.outage_start_h * k_hour;
    const int64_t outage_to = outage_from + rc.outage_hours * k_hour;
    const int64_t end = rc.days * 24 * k_hour;

    // Reference observations every 16 s (true time), absent during the outage.
    eng.schedule_periodic(true_time{8s}, 16s, [&] {
        const int64_t t = eng.now().time_since_epoch().count();
        if (t >= outage_from && t < outage_to)
        {
            return;
        }
        sync::time_observation o{};
        o.source = 1;
        o.kind = sync::reference_kind::ntp;
        o.trust = trust_level::authenticated;
        o.local = tk.monotonic_now();
        const double err = noise.normal(0.0, k_noise_sd_ns);
        o.reference = realtime_time{nanoseconds{k_utc0 + t + sim::round_to_i64(err)}};
        o.uncertainty = 100us; // 5 sigma
        o.stratum = 1;
        o.leap = leap_indicator::none;
        de.on_observation(o);
    });

    // Event loop: service the engine whenever its requested deadline has passed.
    monotonic_time next_service = tk.monotonic_now();
    eng.schedule_periodic(true_time{0s}, 100ms, [&] {
        if (tk.monotonic_now() >= next_service)
        {
            next_service = de.service();
        }
    }, 10);

    run_result r;
    fingerprint fp;
    int64_t last_raw = INT64_MIN;
    int64_t last_mono = INT64_MIN;
    const int64_t converged_after = 2 * k_hour;
    const int64_t recovered_after = outage_to + 2 * k_hour;
    // Oscillator worst case is |42 + 0.05*days + 0.034*100 + rw| ppm; with the 500 ppm adjust
    // limit the monotonic rate stays within 1 +/- 600 ppm.
    constexpr double k_rate_bound = 600e-6;
    eng.schedule_periodic(true_time{0s}, 1s, [&] {
        const int64_t t = eng.now().time_since_epoch().count();
        const int64_t raw = tk.raw_monotonic_now().time_since_epoch().count();
        const int64_t mono = tk.monotonic_now().time_since_epoch().count();
        if (raw < last_raw || mono < last_mono)
        {
            ++r.monotonic_violations;
        }
        if (last_mono != INT64_MIN)
        {
            const double rate = static_cast<double>(mono - last_mono) / 1e9 - 1.0;
            if (std::fabs(rate) > k_rate_bound)
            {
                ++r.rate_violations;
            }
        }
        last_raw = raw;
        last_mono = mono;

        const int64_t err = tk.realtime_now().time_since_epoch().count() - (k_utc0 + t);
        const double abs_err = std::fabs(static_cast<double>(err));
        const clock_quality q = tk.quality();
        if (q.state == sync_state::synchronised || q.state == sync_state::degraded ||
            q.state == sync_state::holdover)
        {
            ++r.synchronised_samples;
            if (abs_err > static_cast<double>(q.max_error.count()))
            {
                ++r.dishonest_bound;
            }
            r.worst_bound_ratio =
                std::max(r.worst_bound_ratio, abs_err / static_cast<double>(q.max_error.count()));
        }
        const bool in_outage = t >= outage_from && t < outage_to;
        if (t >= converged_after && t < outage_from)
        {
            r.worst_tracking_error_ns = std::max(r.worst_tracking_error_ns, abs_err);
        }
        if (t >= recovered_after)
        {
            r.worst_tracking_error_ns = std::max(r.worst_tracking_error_ns, abs_err);
        }
        if (in_outage)
        {
            r.worst_holdover_error_ns = std::max(r.worst_holdover_error_ns, abs_err);
        }
        fp.add(raw);
        fp.add(mono);
        fp.add(err);
        fp.add(static_cast<uint64_t>(q.state));
        ++r.samples;
    }, 100);

    eng.run_until(true_time{nanoseconds{end}});
    r.fingerprint = fp.value;
    r.stats = de.stats();
    r.final_state = tk.quality().state;
    return r;
}

TEST(stress_discipline, days_of_temperature_drift_with_outage_keep_invariants)
{
    run_config rc;
    rc.seed = seed(0x5eed'd15c'0001ULL);
    rc.days = 7 * scale();
    const run_result r = run(rc);
    RecordProperty("seed", std::to_string(rc.seed));
    RecordProperty("days", std::to_string(rc.days));
    RecordProperty("worst_tracking_error_ns", std::to_string(r.worst_tracking_error_ns));
    RecordProperty("worst_holdover_error_ns", std::to_string(r.worst_holdover_error_ns));
    RecordProperty("worst_error_over_max_error", std::to_string(r.worst_bound_ratio));

    EXPECT_EQ(r.samples, static_cast<uint64_t>(rc.days * 86'400 + 1));
    EXPECT_EQ(r.monotonic_violations, 0U);
    EXPECT_EQ(r.rate_violations, 0U);
    EXPECT_EQ(r.dishonest_bound, 0U) << "worst |error| / max_error = " << r.worst_bound_ratio;
    EXPECT_GT(r.synchronised_samples, r.samples / 2U);
    // 20 us white reference noise through a 32 s loop plus temperature slopes up to
    // ~0.14 ppm/h: tracking stays well inside 250 us.
    EXPECT_LT(r.worst_tracking_error_ns, 250'000.0);
    // Six hours of holdover across a temperature ramp: tens of milliseconds at most.
    EXPECT_LT(r.worst_holdover_error_ns, 100'000'000.0);
    EXPECT_EQ(r.stats.steps, 1U); // the initial RTC error only
    EXPECT_EQ(r.stats.holdover_entries, 1U);
    EXPECT_EQ(r.stats.holdover_expiries, 0U);
    EXPECT_EQ(r.final_state, sync_state::synchronised);
}

TEST(stress_discipline, same_seed_reproduces_identical_trace)
{
    run_config rc;
    rc.seed = seed(0x5eed'd15c'0002ULL);
    rc.days = 1;
    rc.outage_start_h = 10;
    rc.outage_hours = 2;
    const run_result a = run(rc);
    const run_result b = run(rc);
    RecordProperty("seed", std::to_string(rc.seed));
    EXPECT_EQ(a.fingerprint, b.fingerprint);
    EXPECT_EQ(a.samples, b.samples);
    rc.seed ^= 1U;
    const run_result c = run(rc);
    EXPECT_NE(a.fingerprint, c.fingerprint);
}

} // namespace
} // namespace chronos::stress
