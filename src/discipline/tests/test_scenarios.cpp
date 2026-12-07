// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Closed-loop validation of the discipline against a virtual oscillator. Every scenario prints
// one "[ metric ]" line (convergence time, residual error, frequency error) for the report;
// the assertions are deliberately looser than the printed numbers so seeds can change.

#include "chronos/discipline/discipline.hpp"
#include "sim_bench.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <vector>

namespace chronos::discipline
{
namespace
{

using namespace std::chrono_literals;
using test::error_stats;
using test::flicker_noise;
using test::k_ns;
using test::sim_bench;

using bench = sim_bench<4>;

constexpr int64_t k_hour = 3600 * k_ns;

struct trace
{
    std::vector<double> t_s;
    std::vector<double> err_ns;

    void add(const bench& b)
    {
        t_s.push_back(b.true_s());
        err_ns.push_back(static_cast<double>(b.realtime_error()));
    }

    /// First time after which |error| stays below @p bound_ns (seconds; -1 if never).
    [[nodiscard]] double convergence(double bound_ns, double from_s = 0.0) const
    {
        double last_bad = from_s;
        bool any = false;
        for (std::size_t i = 0; i < t_s.size(); ++i)
        {
            if (t_s[i] < from_s)
            {
                continue;
            }
            any = true;
            if (std::fabs(err_ns[i]) >= bound_ns)
            {
                last_bad = t_s[i];
            }
        }
        if (!any || last_bad >= t_s.back())
        {
            return -1.0;
        }
        return last_bad - from_s;
    }

    [[nodiscard]] error_stats window(double from_s, double to_s = 1e300) const
    {
        error_stats s;
        for (std::size_t i = 0; i < t_s.size(); ++i)
        {
            if (t_s[i] >= from_s && t_s[i] <= to_s)
            {
                s.add(err_ns[i]);
            }
        }
        return s;
    }
};

// Frequency error of the disciplined clock in ppb: (1 + osc)(1 + f) - 1.
double frequency_error_ppb(bench& b, double osc_ppb)
{
    const double f =
        static_cast<double>(b.tk.frequency().scaled_ppb - b.engine().status().slew.scaled_ppb) /
        65536.0;
    return osc_ppb + f + osc_ppb * f * 1e-9;
}

void metric(const char* name, double conv_s, const error_stats& tail, double freq_err_ppb,
            const char* extra = "")
{
    std::printf("[ metric ] %-34s convergence %8.0f s  residual rms %10.1f ns  max %10.1f ns  "
                "freq err %8.3f ppb %s\n",
                name, conv_s, tail.rms(), tail.max_abs(), freq_err_ppb, extra);
}

discipline_config pps_config()
{
    discipline_config c{};
    c.time_constant_s = 16;
    c.acquisition_samples = 8;
    c.acquisition_min_span = 8s;
    c.reference_timeout = 10s;
    c.max_sample_age = 4s;
    c.target_max_error = 100us;
    c.frequency_uncertainty_floor = frequency_offset::from_ppb(1);
    return c;
}

discipline_config ntp_config()
{
    discipline_config c{};
    c.time_constant_s = 256;
    c.acquisition_samples = 8;
    c.acquisition_min_span = 120s;
    c.reference_timeout = 600s;
    c.max_sample_age = 64s;
    c.target_max_error = 50ms;
    return c;
}

bench::options make(discipline_config c, std::function<double(double)> osc)
{
    bench::options o{};
    o.cfg = c;
    o.oscillator_ppb = std::move(osc);
    return o;
}

struct pps_source
{
    std::mt19937_64 rng;
    double white_ns;
    double bias_ns{0.0};

    void operator()(bench& b)
    {
        std::normal_distribution<double> n(0.0, white_ns);
        b.deliver(b.observation(1, bias_ns + n(rng), 1us, trust_level::local_authority,
                                sync::reference_kind::pps));
    }
};

// ── constant frequency error ────────────────────────────────────

void constant_frequency(double osc_ppb, const char* name)
{
    bench b(make(pps_config(), [osc_ppb](double) { return osc_ppb; }));
    ASSERT_EQ(b.init_result(), errc::ok);
    trace tr;
    pps_source src{std::mt19937_64(11), 100.0};
    b.run_until(4 * k_hour, k_ns,
                [&](bench& s)
                {
                    src(s);
                    tr.add(s);
                });
    const double conv = tr.convergence(1000.0);
    const error_stats tail = tr.window(3600.0);
    const double ferr = frequency_error_ppb(b, osc_ppb);
    metric(name, conv, tail, ferr);
    EXPECT_GE(conv, 0.0);
    EXPECT_LT(conv, 600.0);
    EXPECT_LT(tail.rms(), 200.0);
    EXPECT_LT(tail.max_abs(), 1000.0);
    EXPECT_LT(std::fabs(ferr), 5.0);
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_LE(std::fabs(static_cast<double>(b.realtime_error())),
              static_cast<double>(b.tk.quality().max_error.count()));
    EXPECT_EQ(b.monotonic_violations, 0U);
}

TEST(scenario, constant_50ppm_pps)
{
    constant_frequency(50'000.0, "constant +50 ppm, PPS 100 ns");
}

TEST(scenario, constant_minus_200ppm_pps)
{
    constant_frequency(-200'000.0, "constant -200 ppm, PPS 100 ns");
}

TEST(scenario, constant_50ppm_ntp_like_white_noise)
{
    bench b(make(ntp_config(), [](double) { return 50'000.0; }));
    trace tr;
    std::mt19937_64 rng(5);
    std::normal_distribution<double> n(0.0, 1e6); // 1 ms network jitter
    b.run_until(24 * k_hour, 16 * k_ns,
                [&](bench& s)
                {
                    s.deliver(s.observation(1, n(rng), 5ms, trust_level::unauthenticated));
                    tr.add(s);
                });
    const double conv = tr.convergence(2e6);
    const error_stats tail = tr.window(12 * 3600.0);
    const double ferr = frequency_error_ppb(b, 50'000.0);
    metric("constant +50 ppm, NTP-like 1 ms jitter", conv, tail, ferr, "(poll 16 s, tau 256 s)");
    EXPECT_GE(conv, 0.0);
    EXPECT_LT(conv, 4 * 3600.0);
    EXPECT_LT(tail.rms(), 500e3);
    EXPECT_LT(std::fabs(ferr), 200.0);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

// ── temperature-like drift ──────────────────────────────────────

double thermal_ppb(double t)
{
    // 20 ppm offset, 2 ppm diurnal swing, 0.5 ppm with a 1 h period (HVAC cycling).
    return 20'000.0 + 2'000.0 * std::sin(2.0 * std::numbers::pi * t / 86'400.0) +
           500.0 * std::sin(2.0 * std::numbers::pi * t / 3'600.0);
}

class modelled_sensor final : public temperature_sensor
{
public:
    explicit modelled_sensor(const bench* b)
        : m_b(b)
    {
    }
    result<int32_t> read_mdegc() noexcept override
    {
        // Temperature whose linear model (-1 ppm/degC) explains the 1 h component exactly.
        const double t = m_b->true_s();
        return static_cast<int32_t>(
            std::lround(25'000.0 + 500.0 * std::sin(2.0 * std::numbers::pi * t / 3'600.0)));
    }

private:
    const bench* m_b;
};

TEST(scenario, temperature_like_drift_with_and_without_compensation)
{
    for (int compensate = 0; compensate < 2; ++compensate)
    {
        bench b(make(pps_config(), thermal_ppb));
        modelled_sensor sensor(&b);
        if (compensate != 0)
        {
            temperature_model m{};
            m.reference_mdegc = 25'000;
            m.linear_per_degc = frequency_offset::from_ppb(-1'000).scaled_ppb;
            b.engine().set_temperature_compensation(&sensor, m);
        }
        trace tr;
        pps_source src{std::mt19937_64(17), 100.0};
        b.run_until(48 * k_hour, k_ns,
                    [&](bench& s)
                    {
                        src(s);
                        tr.add(s);
                    });
        const error_stats tail = tr.window(3600.0);
        const double ferr = frequency_error_ppb(b, thermal_ppb(b.true_s()));
        metric(compensate != 0 ? "thermal drift, compensated" : "thermal drift, uncompensated",
               tr.convergence(1000.0), tail, ferr);
        EXPECT_LT(tail.max_abs(), 2000.0);
        EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
        EXPECT_EQ(b.monotonic_violations, 0U);
    }
}

// ── noise ───────────────────────────────────────────────────────

TEST(scenario, white_plus_flicker_phase_noise)
{
    bench b(make(pps_config(), [](double) { return 35'000.0; }));
    trace tr;
    std::mt19937_64 rng(23);
    std::normal_distribution<double> white(0.0, 200.0);
    flicker_noise flicker(29);
    b.run_until(12 * k_hour, k_ns,
                [&](bench& s)
                {
                    s.deliver(s.observation(1, white(rng) + 500.0 * flicker.next(), 3us,
                                            trust_level::local_authority,
                                            sync::reference_kind::pps));
                    tr.add(s);
                });
    const error_stats tail = tr.window(3600.0);
    metric("white 200 ns + flicker 500 ns, PPS", tr.convergence(3000.0), tail,
           frequency_error_ppb(b, 35'000.0));
    EXPECT_LT(tail.rms(), 1000.0);
    EXPECT_LT(tail.max_abs(), 5000.0);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

// ── asymmetric delay ────────────────────────────────────────────

TEST(scenario, asymmetric_delay_bias_is_unobservable_but_bounded)
{
    // A 3 ms path asymmetry shifts every measurement identically; no one-way-agnostic method
    // can see it. The clock converges to the biased time, and the published max_error stays
    // honest only because the producer's uncertainty (delay / 2 = 5 ms) covers the bias.
    bench b(make(ntp_config(), [](double) { return -10'000.0; }));
    trace tr;
    std::mt19937_64 rng(31);
    std::normal_distribution<double> n(0.0, 200e3);
    bool honest = true;
    b.run_until(12 * k_hour, 16 * k_ns,
                [&](bench& s)
                {
                    s.deliver(s.observation(1, 3e6 + n(rng), 5ms, trust_level::authenticated));
                    tr.add(s);
                    if (s.true_s() > 600.0 &&
                        std::fabs(static_cast<double>(s.realtime_error())) >
                            static_cast<double>(s.tk.quality().max_error.count()))
                    {
                        honest = false;
                    }
                });
    const error_stats tail = tr.window(6 * 3600.0);
    metric("asymmetric delay +3 ms (unobservable)", -1.0, tail, frequency_error_ppb(b, -10'000.0),
           "(mean error = bias)");
    std::printf("[ metric ] asymmetric delay: mean error %.1f us, bias 3000 us\n",
                tail.mean() / 1e3);
    EXPECT_NEAR(tail.mean(), 3e6, 100e3);
    EXPECT_TRUE(honest);
}

// ── holdover ────────────────────────────────────────────────────

TEST(scenario, reference_loss_holdover_drift_stays_within_bound)
{
    // Oscillator: 30 ppm plus a 0.5 ppb/s ramp after the loss (unmodelled wander).
    auto osc = [](double t) { return 30'000.0 + ((t > 7200.0) ? 0.05 * (t - 7200.0) : 0.0); };
    discipline_config c = pps_config();
    c.aging_per_hour = frequency_offset::from_ppb(200);
    c.holdover_max_duration = 6h;
    c.holdover_max_error = 1s;
    bench b(make(c, osc));
    pps_source src{std::mt19937_64(37), 100.0};
    b.run_until(2 * k_hour, k_ns, [&](bench& s) { src(s); });
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    const double f_before = frequency_error_ppb(b, osc(b.true_s()));
    bool honest_max = true;
    double worst_ratio_est = 0.0;
    double drift_1h = 0.0;
    double max_1h = 0.0;
    double est_1h = 0.0;
    b.run_until(4 * k_hour, k_ns, {},
                [&](bench& s)
                {
                    const double err = std::fabs(static_cast<double>(s.realtime_error()));
                    const clock_quality q = s.tk.quality();
                    if (err > static_cast<double>(q.max_error.count()))
                    {
                        honest_max = false;
                    }
                    if (s.true_s() > 7300.0)
                    {
                        worst_ratio_est = std::max(worst_ratio_est,
                                                   err / static_cast<double>(q.est_error.count()));
                    }
                    if (drift_1h == 0.0 && s.true_s() >= 3 * 3600.0)
                    {
                        drift_1h = err;
                        max_1h = static_cast<double>(q.max_error.count());
                        est_1h = static_cast<double>(q.est_error.count());
                    }
                });
    std::printf("[ metric ] holdover 1 h: drift %.1f us, est_error %.1f us, max_error %.1f us "
                "(freq err at loss %.3f ppb, ramp 0.05 ppb/s); worst |err|/est %.2f\n",
                drift_1h / 1e3, est_1h / 1e3, max_1h / 1e3, f_before, worst_ratio_est);
    EXPECT_TRUE(honest_max);
    EXPECT_EQ(b.tk.quality().state, sync_state::holdover);
    EXPECT_LT(drift_1h, max_1h);
    EXPECT_EQ(b.monotonic_violations, 0U);
    // Reacquisition: no realtime step, monotonic continuous.
    const uint32_t steps = b.engine().stats().steps;
    trace tr;
    b.run_until(5 * k_hour, k_ns,
                [&](bench& s)
                {
                    src(s);
                    tr.add(s);
                });
    EXPECT_EQ(b.engine().stats().steps, steps);
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    metric("reacquisition after 2 h holdover", tr.convergence(1000.0, 4 * 3600.0),
           tr.window(4.5 * 3600.0), frequency_error_ppb(b, osc(b.true_s())));
    EXPECT_EQ(b.monotonic_violations, 0U);
}

// ── sudden reference changes ────────────────────────────────────

TEST(scenario, sudden_reference_step_outlier_versus_genuine_change)
{
    bench b(make(pps_config(), [](double) { return 10'000.0; }));
    pps_source src{std::mt19937_64(41), 100.0};
    b.run_until(k_hour, k_ns, [&](bench& s) { src(s); });
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    // One 5 ms outlier: rejected, no visible effect.
    const uint32_t rejected = b.engine().stats().rejected_outlier;
    src.bias_ns = 5e6;
    b.run_until(b.true_ns() + k_ns, k_ns, [&](bench& s) { src(s); });
    src.bias_ns = 0.0;
    trace before;
    b.run_until(b.true_ns() + 600 * k_ns, k_ns,
                [&](bench& s)
                {
                    src(s);
                    before.add(s);
                });
    EXPECT_EQ(b.engine().stats().rejected_outlier, rejected + 1U);
    EXPECT_LT(before.window(0.0).max_abs(), 1000.0);
    // The reference genuinely moves by 5 ms (e.g. it was re-synchronised upstream).
    src.bias_ns = 5e6;
    const double t0 = b.true_s();
    trace after;
    b.run_until(b.true_ns() + k_hour, k_ns,
                [&](bench& s)
                {
                    src(s);
                    after.add(s);
                });
    const double conv = after.convergence(1000.0 + 5e6, t0);
    std::vector<double> shifted;
    error_stats tail;
    for (std::size_t i = 0; i < after.t_s.size(); ++i)
    {
        if (after.t_s[i] > t0 + 1800.0)
        {
            tail.add(after.err_ns[i] - 5e6);
        }
    }
    trace rel;
    for (std::size_t i = 0; i < after.t_s.size(); ++i)
    {
        rel.t_s.push_back(after.t_s[i]);
        rel.err_ns.push_back(after.err_ns[i] - 5e6);
    }
    metric("genuine 5 ms reference step (slewed)", rel.convergence(1000.0, t0), tail,
           frequency_error_ppb(b, 10'000.0));
    (void)conv;
    EXPECT_LT(tail.max_abs(), 1000.0);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

TEST(scenario, large_initial_offset_is_stepped_once)
{
    // An RTC an hour behind exceeds the default 1000 s panic threshold: refused, faulted.
    auto o = make(pps_config(), [](double) { return -75'000.0; });
    o.start_with_rtc = true;
    o.rtc_error = -3600s;
    {
        bench p(o);
        pps_source s0{std::mt19937_64(43), 100.0};
        p.run_until(60 * k_ns, k_ns, [&](bench& s) { s0(s); });
        EXPECT_EQ(p.engine().stats().steps, 0U);
        EXPECT_EQ(p.tk.quality().state, sync_state::faulted);
    }
    // With the panic threshold raised by policy, it is stepped exactly once.
    o.cfg.panic_threshold = 2h;
    bench b(o);
    trace tr;
    pps_source src{std::mt19937_64(43), 100.0};
    b.run_until(k_hour, k_ns,
                [&](bench& s)
                {
                    src(s);
                    tr.add(s);
                });
    EXPECT_EQ(b.engine().stats().steps, 1U);
    metric("RTC 1 h behind, -75 ppm (one step)", tr.convergence(1000.0), tr.window(1800.0),
           frequency_error_ppb(b, -75'000.0));
    EXPECT_LT(tr.window(1800.0).max_abs(), 1000.0);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

// ── disagreeing references ──────────────────────────────────────

TEST(scenario, slowly_diverging_falseticker_is_dropped)
{
    bench b(make(ntp_config(), [](double) { return 15'000.0; }));
    std::mt19937_64 rng(47);
    std::normal_distribution<double> n(0.0, 300e3);
    bool selected_bad_late = false;
    b.run_until(12 * k_hour, 16 * k_ns,
                [&](bench& s)
                {
                    // Server 3 drifts away at 5 ppm (its own clock lost lock upstream).
                    const double drift = (s.true_s() > 3600.0) ? 5e3 * (s.true_s() - 3600.0) : 0.0;
                    s.deliver(s.observation(1, n(rng), 2ms));
                    s.deliver(s.observation(2, n(rng), 2ms));
                    s.deliver(s.observation(3, n(rng) + drift, 2ms));
                    const discipline_status st = s.engine().status();
                    if (s.true_s() > 4 * 3600.0 && st.has_selection && st.selected == 3U)
                    {
                        selected_bad_late = true;
                    }
                });
    EXPECT_FALSE(selected_bad_late);
    EXPECT_EQ(b.engine().references()[2].health, reference_health::falseticker);
    std::printf("[ metric ] falseticker: flagged after drift; final error %.1f us\n",
                static_cast<double>(b.realtime_error()) / 1e3);
    EXPECT_LT(std::llabs(b.realtime_error()), 2'000'000);
}

// ── long duration ───────────────────────────────────────────────

TEST(scenario, thirty_days_stable_without_overflow)
{
    discipline_config c = pps_config();
    c.time_constant_s = 64;
    c.service_interval = 4s;
    c.reference_timeout = 64s;
    c.max_sample_age = 16s;
    // 100 ppm plus a frequency random walk (aging/wander) of ~1 ppb per sqrt(hour).
    std::mt19937_64 walk_rng(53);
    std::normal_distribution<double> step(0.0, 1.0);
    double walk = 0.0;
    double last_t = 0.0;
    auto osc = [&](double t)
    {
        while (t - last_t >= 3600.0)
        {
            walk += step(walk_rng);
            last_t += 3600.0;
        }
        return 100'000.0 + walk;
    };
    bench b(make(c, osc));
    pps_source src{std::mt19937_64(59), 200.0};
    error_stats day_last;
    double worst_after_day1 = 0.0;
    b.run_until(30 * 24 * k_hour, 16 * k_ns,
                [&](bench& s)
                {
                    src(s);
                    const double e = std::fabs(static_cast<double>(s.realtime_error()));
                    if (s.true_s() > 86'400.0)
                    {
                        worst_after_day1 = std::max(worst_after_day1, e);
                    }
                    if (s.true_s() > 29.0 * 86'400.0)
                    {
                        day_last.add(static_cast<double>(s.realtime_error()));
                    }
                });
    metric("30 days, 100 ppm + random walk", -1.0, day_last,
           frequency_error_ppb(b, osc(b.true_s())), "(day 30, 16 s samples)");
    std::printf("[ metric ] 30 days: worst |error| after day 1 %.1f ns, services %llu\n",
                worst_after_day1, static_cast<unsigned long long>(b.services));
    EXPECT_LT(worst_after_day1, 3000.0);
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_LT(b.tk.quality().max_error, 1ms);
    EXPECT_EQ(b.monotonic_violations, 0U);
    EXPECT_EQ(b.engine().stats().steps, 1U);
    EXPECT_EQ(b.engine().stats().frequency_errors, 0U);
}

} // namespace
} // namespace chronos::discipline
