// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/pps.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <random>

namespace chronos::gnss
{
namespace
{

constexpr int64_t k_s = 1'000'000'000;

monotonic_time at(int64_t ns)
{
    return monotonic_time{nanoseconds{ns}};
}

/// Synthetic pulse train in the local monotonic domain: pulse k at
/// t0 + k * (1 s + drift) + gaussian jitter.
struct train
{
    int64_t t0{5 * k_s + 123'456};
    int64_t drift_ns_per_s{0};
    double jitter_sigma_ns{0.0};
    std::mt19937_64 rng{0xC0FFEE};

    int64_t ideal(int64_t k) const
    {
        return t0 + k * (k_s + drift_ns_per_s);
    }
    int64_t operator()(int64_t k)
    {
        std::normal_distribution<double> d(0.0, jitter_sigma_ns);
        const double j = jitter_sigma_ns > 0.0 ? d(rng) : 0.0;
        return ideal(k) + static_cast<int64_t>(std::llround(j));
    }
};

struct fixture
{
    explicit fixture(const pps_config& c = {}) : engine(c, window)
    {
    }
    pps_result edge(int64_t ns, signal_edge e = signal_edge::unspecified)
    {
        return engine.on_edge(pps_capture{at(ns), e, false, 0});
    }
    std::array<pps_window_entry, 64> window{};
    pps_engine engine;
};

TEST(pps, clean_train_locks_and_numbers_pulses)
{
    fixture f;
    train tr;
    EXPECT_EQ(f.engine.state(), pps_state::idle);
    EXPECT_EQ(f.engine.frequency().error(), errc::unavailable);
    EXPECT_EQ(f.edge(tr(0)).verdict, pulse_verdict::anchored);
    EXPECT_EQ(f.engine.state(), pps_state::acquiring);
    for (int64_t k = 1; k < 10; ++k)
    {
        const pps_result r = f.edge(tr(k));
        ASSERT_EQ(r.verdict, pulse_verdict::accepted);
        EXPECT_EQ(r.pulse.index, static_cast<uint64_t>(k));
        EXPECT_EQ(r.pulse.generation, 1U);
        EXPECT_EQ(r.pulse.missed, 0U);
        EXPECT_EQ(f.engine.state(), k >= 3 ? pps_state::locked : pps_state::acquiring);
    }
    EXPECT_EQ(f.engine.frequency().value().scaled_ppb, 0);
    EXPECT_EQ(f.engine.estimated_period().count(), k_s);
    EXPECT_EQ(f.engine.statistics().jitter_max.count(), 0);
}

TEST(pps, estimates_frequency_offset_in_fixed_point)
{
    for (const int64_t drift : {25'000, -7'321, 1})
    {
        fixture f;
        train tr;
        tr.drift_ns_per_s = drift; // local clock runs fast by drift ppb
        for (int64_t k = 0; k < 100; ++k)
        {
            (void)f.edge(tr(k));
        }
        const auto fo = f.engine.frequency();
        ASSERT_TRUE(fo.has_value());
        // Exact: (63 * drift) / (63 s) = drift ppb.
        EXPECT_EQ(fo.value().scaled_ppb, drift * frequency_offset::k_scale) << drift;
        EXPECT_EQ(f.engine.estimated_period().count(), k_s + drift);
    }
}

TEST(pps, jitter_statistics_and_frequency_with_seeded_noise)
{
    fixture f;
    train tr;
    tr.drift_ns_per_s = 12'000;
    tr.jitter_sigma_ns = 200.0;
    for (int64_t k = 0; k < 500; ++k)
    {
        ASSERT_NE(f.edge(tr(k)).verdict, pulse_verdict::spurious);
    }
    const pps_statistics s = f.engine.statistics();
    EXPECT_EQ(s.jitter_samples, 64U);
    // Interval error of independent jitter has sigma * sqrt(2) ~ 283 ns.
    EXPECT_GT(s.jitter_rms.count(), 150);
    EXPECT_LT(s.jitter_rms.count(), 450);
    EXPECT_LT(s.jitter_max.count(), 2'000);
    // Endpoint estimate over 63 s: error ~ 283 ns / 63 s ~ 4.5 ppb (1 sigma); allow 25 ppb.
    const int64_t ppb = f.engine.frequency().value().ppb();
    EXPECT_NEAR(static_cast<double>(ppb), 12'000.0, 25.0);
    EXPECT_EQ(f.engine.state(), pps_state::locked);
}

TEST(pps, missing_pulses_are_counted_and_long_dropout_re_acquires)
{
    fixture f;
    train tr;
    for (int64_t k = 0; k < 10; ++k)
    {
        (void)f.edge(tr(k));
    }
    // Drop 10 and 11: within max_missing (2), lock kept.
    pps_result r = f.edge(tr(12));
    EXPECT_EQ(r.verdict, pulse_verdict::accepted);
    EXPECT_EQ(r.pulse.missed, 2U);
    EXPECT_EQ(r.pulse.index, 12U);
    EXPECT_EQ(f.engine.state(), pps_state::locked);
    // Drop 13..15 (3 missing): re-acquire, numbering continues.
    r = f.edge(tr(16));
    EXPECT_EQ(r.pulse.missed, 3U);
    EXPECT_EQ(r.pulse.index, 16U);
    EXPECT_EQ(r.pulse.generation, 1U);
    EXPECT_EQ(f.engine.state(), pps_state::acquiring);
    for (int64_t k = 17; k < 20; ++k)
    {
        (void)f.edge(tr(k));
    }
    EXPECT_EQ(f.engine.state(), pps_state::locked);
    EXPECT_EQ(f.engine.statistics().missing, 5U);
}

TEST(pps, extra_duplicate_and_out_of_order_edges_are_rejected)
{
    fixture f;
    train tr;
    for (int64_t k = 0; k < 6; ++k)
    {
        (void)f.edge(tr(k));
    }
    EXPECT_EQ(f.edge(tr(5) + 400'000'000).verdict, pulse_verdict::spurious);  // extra
    EXPECT_EQ(f.edge(tr(5) + 300).verdict, pulse_verdict::duplicate);          // bounce
    EXPECT_EQ(f.edge(tr(5) - 2 * k_s).verdict, pulse_verdict::out_of_order);
    EXPECT_EQ(f.edge(tr(6)).verdict, pulse_verdict::accepted);
    EXPECT_EQ(f.edge(tr(7) - 600'000'000).verdict, pulse_verdict::spurious);
    EXPECT_EQ(f.edge(tr(7)).verdict, pulse_verdict::accepted);
    EXPECT_EQ(f.engine.last_pulse().index, 7U);
    const pps_statistics s = f.engine.statistics();
    EXPECT_EQ(s.spurious, 2U);
    EXPECT_EQ(s.duplicates, 1U);
    EXPECT_EQ(s.out_of_order, 1U);
    EXPECT_EQ(f.engine.state(), pps_state::locked);
}

TEST(pps, phase_jump_re_anchors_after_consistent_rejections)
{
    fixture f;
    train tr;
    for (int64_t k = 0; k < 8; ++k)
    {
        (void)f.edge(tr(k));
    }
    // Receiver restarts with a 300 ms phase shift.
    const int64_t shift = 300'000'000;
    EXPECT_EQ(f.edge(tr(8) + shift).verdict, pulse_verdict::spurious);
    EXPECT_EQ(f.edge(tr(9) + shift).verdict, pulse_verdict::spurious);
    const pps_result r = f.edge(tr(10) + shift);
    EXPECT_EQ(r.verdict, pulse_verdict::anchored);
    EXPECT_EQ(r.pulse.generation, 2U);
    EXPECT_EQ(r.pulse.index, 0U);
    EXPECT_EQ(f.edge(tr(11) + shift).verdict, pulse_verdict::accepted);
    // Inconsistent stray edges never re-anchor.
    fixture g;
    for (int64_t k = 0; k < 8; ++k)
    {
        (void)g.edge(tr.ideal(k));
    }
    EXPECT_EQ(g.edge(tr.ideal(8) + 300'000'000).verdict, pulse_verdict::spurious);
    EXPECT_EQ(g.edge(tr.ideal(8) + 700'000'000).verdict, pulse_verdict::spurious);
    EXPECT_EQ(g.edge(tr.ideal(9) + 100'000'000).verdict, pulse_verdict::spurious);
    EXPECT_EQ(g.edge(tr.ideal(10)).verdict, pulse_verdict::accepted);
    EXPECT_EQ(g.engine.last_pulse().generation, 1U);
}

TEST(pps, holdover_and_loss_are_time_driven)
{
    fixture f;
    train tr;
    for (int64_t k = 0; k < 6; ++k)
    {
        (void)f.edge(tr(k));
    }
    EXPECT_EQ(f.engine.service(at(tr.ideal(6) + 1'000)), pps_state::locked);
    EXPECT_EQ(f.engine.service(at(tr.ideal(8) + 2'000'000)), pps_state::holdover);
    // Pulses return after a 10 s gap: same generation, numbering bridged, re-acquiring.
    const pps_result r = f.edge(tr(15));
    EXPECT_EQ(r.verdict, pulse_verdict::accepted);
    EXPECT_EQ(r.pulse.index, 15U);
    EXPECT_EQ(r.pulse.missed, 9U);
    EXPECT_EQ(f.engine.state(), pps_state::acquiring);
    // Then silence beyond the holdover limit: lost; next pulse starts a new generation.
    EXPECT_EQ(f.engine.service(at(tr.ideal(15) + 61 * k_s)), pps_state::lost);
    const pps_result a = f.edge(tr(80));
    EXPECT_EQ(a.verdict, pulse_verdict::anchored);
    EXPECT_EQ(a.pulse.generation, 2U);
}

TEST(pps, unbridgeable_gap_re_anchors_without_service)
{
    pps_config c;
    c.max_rate_error_ppm = 100'000; // 10 %: 6 periods accumulate >= period / 2
    fixture f(c);
    train tr;
    for (int64_t k = 0; k < 4; ++k)
    {
        (void)f.edge(tr(k));
    }
    EXPECT_EQ(f.edge(tr(5)).verdict, pulse_verdict::accepted); // 2 periods: 1 ms + 100 ms
    EXPECT_EQ(f.edge(tr(11)).verdict, pulse_verdict::anchored);
    // Gap beyond holdover_limit without service() also re-anchors.
    EXPECT_EQ(f.edge(tr(100)).verdict, pulse_verdict::anchored);
    EXPECT_EQ(f.engine.last_pulse().generation, 3U);
}

TEST(pps, polarity_and_trailing_edges)
{
    pps_config c;
    c.pulse_width = nanoseconds{100'000'000};
    fixture f(c);
    train tr;
    for (int64_t k = 0; k < 5; ++k)
    {
        EXPECT_NE(f.edge(tr(k), signal_edge::rising).verdict, pulse_verdict::spurious);
        EXPECT_EQ(f.edge(tr(k) + 100'000'000, signal_edge::falling).verdict,
                  pulse_verdict::trailing_edge);
    }
    EXPECT_EQ(f.engine.statistics().width_violations, 0U);
    EXPECT_EQ(f.engine.statistics().accepted, 4U);

    // Mis-configured polarity: falling edges taken as on-time, rising ones measure a 900 ms
    // "width" and are flagged.
    pps_config inv = c;
    inv.polarity = pulse_polarity::active_low;
    fixture g(inv);
    for (int64_t k = 0; k < 5; ++k)
    {
        (void)g.edge(tr.ideal(k), signal_edge::rising);
        (void)g.edge(tr.ideal(k) + 100'000'000, signal_edge::falling);
    }
    EXPECT_EQ(g.engine.statistics().accepted, 4U);
    EXPECT_EQ(g.engine.statistics().width_violations, 4U);
    EXPECT_EQ(g.engine.last_pulse().on_time, at(tr.ideal(4) + 100'000'000));

    // Hardware that reports both edges without direction: width separates them.
    fixture h(c);
    for (int64_t k = 0; k < 5; ++k)
    {
        (void)h.edge(tr.ideal(k));
        EXPECT_EQ(h.edge(tr.ideal(k) + 100'000'000).verdict, pulse_verdict::trailing_edge);
    }
    EXPECT_EQ(h.engine.last_pulse().index, 4U);
    EXPECT_EQ(h.engine.statistics().spurious, 0U);
}

TEST(pps, delay_compensation_and_sequence_numbers)
{
    pps_config c;
    c.delay_compensation = nanoseconds{57}; // e.g. 11 m of coax at ~5.2 ns/m
    fixture f(c);
    train tr;
    pps_result r = f.engine.on_edge(pps_capture{at(tr.ideal(0)), signal_edge::rising, true, 100});
    EXPECT_EQ(r.pulse.on_time, at(tr.ideal(0) - 57));
    r = f.engine.on_edge(pps_capture{at(tr.ideal(1)), signal_edge::rising, true, 101});
    EXPECT_EQ(r.verdict, pulse_verdict::accepted);
    // Same sequence re-delivered (even with a different timestamp) is a duplicate.
    r = f.engine.on_edge(pps_capture{at(tr.ideal(1) + 5'000'000), signal_edge::rising, true, 101});
    EXPECT_EQ(r.verdict, pulse_verdict::duplicate);
    // Sequence jumps by 3 for one period: events lost before delivery.
    r = f.engine.on_edge(pps_capture{at(tr.ideal(2)), signal_edge::rising, true, 104});
    EXPECT_EQ(r.verdict, pulse_verdict::accepted);
    EXPECT_EQ(f.engine.statistics().sequence_gaps, 1U);
    // A rejected stray edge in between keeps the count consistent (no gap reported).
    (void)f.engine.on_edge(pps_capture{at(tr.ideal(2) + 500'000'000), signal_edge::rising, true, 105});
    r = f.engine.on_edge(pps_capture{at(tr.ideal(3)), signal_edge::rising, true, 106});
    EXPECT_EQ(r.verdict, pulse_verdict::accepted);
    EXPECT_EQ(f.engine.statistics().sequence_gaps, 1U);
    // Wrap of the 32-bit sequence.
    fixture g;
    (void)g.engine.on_edge(pps_capture{at(tr.ideal(0)), signal_edge::rising, true, UINT32_MAX});
    (void)g.engine.on_edge(pps_capture{at(tr.ideal(1)), signal_edge::rising, true, 0});
    EXPECT_EQ(g.engine.statistics().sequence_gaps, 0U);
}

TEST(pps, invalid_configuration_rejects_everything)
{
    pps_config c;
    c.tolerance = nanoseconds{300'000'000};
    EXPECT_EQ(pps_engine::validate(c, 8), errc::invalid_argument);
    EXPECT_EQ(pps_engine::validate(pps_config{}, 1), errc::invalid_argument);
    EXPECT_EQ(pps_engine::validate(pps_config{}, 2), errc::ok);
    pps_config z;
    z.period = nanoseconds{0};
    EXPECT_EQ(pps_engine::validate(z, 8), errc::invalid_argument);
    fixture f(c);
    EXPECT_EQ(f.engine.config_status(), errc::invalid_argument);
    EXPECT_EQ(f.edge(k_s).verdict, pulse_verdict::spurious);
    EXPECT_EQ(f.engine.state(), pps_state::idle);
}

TEST(pps, extreme_timestamps_saturate_instead_of_overflowing)
{
    fixture f;
    EXPECT_EQ(f.edge(INT64_MIN + 5).verdict, pulse_verdict::anchored);
    EXPECT_EQ(f.edge(INT64_MAX - 5).verdict, pulse_verdict::anchored);
    EXPECT_EQ(f.edge(INT64_MIN + 7).verdict, pulse_verdict::out_of_order);
    EXPECT_EQ(f.engine.service(at(INT64_MIN)), pps_state::acquiring);
    pps_config c;
    c.delay_compensation = nanoseconds{-2'000'000'000'000};
    EXPECT_EQ(pps_engine::validate(c, 8), errc::invalid_argument);
}

TEST(pps, small_window_wraps_and_reset_clears)
{
    std::array<pps_window_entry, 2> w{};
    pps_engine e(pps_config{}, w);
    train tr;
    tr.drift_ns_per_s = 1'000;
    for (int64_t k = 0; k < 10; ++k)
    {
        (void)e.on_edge(pps_capture{at(tr(k)), signal_edge::unspecified, false, 0});
    }
    EXPECT_EQ(e.frequency().value().ppb(), 1'000);
    EXPECT_EQ(e.statistics().jitter_samples, 2U);
    e.reset();
    EXPECT_EQ(e.state(), pps_state::idle);
    EXPECT_EQ(e.frequency().error(), errc::unavailable);
}

TEST(pps, capture_time_from_ticks)
{
    tick_correlation c{1'000, at(10 * k_s), 1'000'000, 0xFFFF'FFFFU};
    EXPECT_EQ(capture_time(c, 2'000).value(), at(10 * k_s + 1'000'000));
    EXPECT_EQ(capture_time(c, 500).value(), at(10 * k_s - 500'000));
    // Counter wrapped between reference and capture.
    tick_correlation w{0xFFFF'FF00U, at(10 * k_s), 1'000'000, 0xFFFF'FFFFU};
    EXPECT_EQ(capture_time(w, 0x10).value(), at(10 * k_s + 272'000));
    // 32 kHz counter, nearest rounding: 1 tick = 30517.578125 ns.
    tick_correlation s{0, at(0), 32'768, 0xFFFFFFU};
    EXPECT_EQ(capture_time(s, 1).value(), at(30'518));
    EXPECT_EQ(capture_time(tick_correlation{}, 1).error(), errc::invalid_argument);
    tick_correlation edge{0, at(INT64_MAX - 10), 1'000'000'000, UINT64_MAX};
    EXPECT_EQ(capture_time(edge, 100).error(), errc::overflow);
}

} // namespace
} // namespace chronos::gnss
