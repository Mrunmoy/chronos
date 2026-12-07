// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/detail/civil.hpp"
#include "chronos/gnss/nmea_time.hpp"
#include "chronos/gnss/pps_reference.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace chronos::gnss
{
namespace
{

constexpr int64_t k_ms = 1'000'000;
constexpr int64_t k_s = 1'000'000'000;
constexpr int64_t k_utc0 = 1'780'000'000; // 2026-05-28T20:26:40Z

class recording_sink final : public sync::observation_sink
{
public:
    void on_observation(const sync::time_observation& o) noexcept override
    {
        observations.push_back(o);
    }
    void on_reference_status(sync::reference_id, sync::reference_status s) noexcept override
    {
        statuses.push_back(s);
    }
    std::vector<sync::time_observation> observations;
    std::vector<sync::reference_status> statuses;
};

class fake_clock final : public core::clock_reader
{
public:
    monotonic_time monotonic_now() const noexcept override
    {
        return {};
    }
    realtime_time realtime_now() const noexcept override
    {
        return {};
    }
    realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch() + offset};
    }
    clock_quality quality() const noexcept override
    {
        return q;
    }
    nanoseconds offset{0};
    clock_quality q{};
};

std::string rmc(int64_t unix_s, char status)
{
    const int64_t days = core::detail::floor_div(unix_s, 86'400);
    const int64_t sod = unix_s - days * 86'400;
    const core::detail::ymd d = core::detail::civil_from_days(days);
    char body[96];
    std::snprintf(body, sizeof body, "GNRMC,%02lld%02lld%02lld.00,%c,4404.13401,N,12118.85633,W,0.04,,%02u%02u%02lld,,,%c",
                  static_cast<long long>(sod / 3600), static_cast<long long>(sod / 60 % 60),
                  static_cast<long long>(sod % 60), status, d.day, d.month,
                  static_cast<long long>(d.year % 100), status == 'A' ? 'A' : 'N');
    unsigned sum = 0;
    for (const char* p = body; *p != '\0'; ++p)
    {
        sum ^= static_cast<unsigned char>(*p);
    }
    char out[128];
    std::snprintf(out, sizeof out, "$%s*%02X\r\n", body, sum);
    return out;
}

/// GNSS receiver + capture simulation in the local monotonic domain.
struct receiver_sim
{
    int64_t t0{50 * k_s};
    int64_t drift_ns_per_s{20'000};
    double jitter_ns{100.0};
    std::mt19937_64 rng{0x5EED};

    monotonic_time pulse(int64_t k)
    {
        std::normal_distribution<double> d(0.0, jitter_ns);
        return monotonic_time{
            nanoseconds{t0 + k * (k_s + drift_ns_per_s) + static_cast<int64_t>(std::llround(d(rng)))}};
    }
};

struct harness
{
    explicit harness(pps_reference_config rc = {}, matcher_config mc = {},
                     const core::clock_reader* clk = nullptr)
        : ref(rc, pps_config{}, mc, window, sink, clk)
    {
    }

    /// Pulse k (if @p with_pulse), then RMC for k sent 120 ms later at ~1 ms per byte.
    void second(int64_t k, bool with_pulse = true, bool with_message = true, char status = 'A')
    {
        const monotonic_time p = sim.pulse(k);
        last_pulse = p;
        if (with_pulse)
        {
            (void)ref.on_edge(pps_capture{p, signal_edge::rising, false, 0});
        }
        if (with_message)
        {
            monotonic_time t = p + nanoseconds{120 * k_ms};
            for (const char c : rmc(k_utc0 + k, status))
            {
                const auto m = nmea.push(c, t);
                if (m.has_value())
                {
                    ref.on_message(m.value());
                }
                t += nanoseconds{k_ms};
            }
        }
        for (int i = 1; i <= 4; ++i)
        {
            ref.service(p + nanoseconds{i * 250 * k_ms});
        }
    }

    std::array<pps_window_entry, 32> window{};
    recording_sink sink;
    nmea_time_source nmea{};
    receiver_sim sim;
    pps_time_reference ref;
    monotonic_time last_pulse{};
};

TEST(pps_time_reference, nmea_and_pps_end_to_end)
{
    harness h;
    ASSERT_EQ(h.ref.config_status(), errc::ok);
    for (int64_t k = 0; k < 30; ++k)
    {
        h.second(k);
    }
    // First pulse anchors, confirmation needs 3 pairings: labels from pulse 2.
    ASSERT_EQ(h.sink.observations.size(), 28U);
    for (std::size_t i = 0; i < h.sink.observations.size(); ++i)
    {
        const sync::time_observation& o = h.sink.observations[i];
        const auto k = static_cast<int64_t>(i) + 2;
        EXPECT_EQ(o.kind, sync::reference_kind::pps);
        EXPECT_EQ(o.trust, trust_level::unauthenticated);
        EXPECT_EQ(o.reference.time_since_epoch().count(), (k_utc0 + k) * k_s);
        EXPECT_EQ(o.stratum, 0);
        EXPECT_FALSE(o.derived);
        EXPECT_FALSE(o.tai_offset_valid);
        EXPECT_GE(o.uncertainty.count(), 1'100);
        EXPECT_LT(o.uncertainty.count(), 1'100 + 2'000);
    }
    // Local instant of the last observation is the last captured pulse.
    EXPECT_EQ(h.sink.observations.back().local, h.last_pulse);
    EXPECT_EQ(h.ref.status(), sync::reference_status::reachable);
    ASSERT_FALSE(h.sink.statuses.empty());
    EXPECT_EQ(h.sink.statuses.front(), sync::reference_status::reachable);
    // Rate of the local clock against the pulses: +20 ppm.
    EXPECT_NEAR(static_cast<double>(h.ref.engine().frequency().value().ppb()), 20'000.0, 30.0);

    // Receiver loses its fix: no observations, status unsynchronised.
    const std::size_t before = h.sink.observations.size();
    for (int64_t k = 30; k < 33; ++k)
    {
        h.second(k, true, true, 'V');
    }
    EXPECT_EQ(h.sink.observations.size(), before);
    EXPECT_EQ(h.ref.status(), sync::reference_status::unsynchronised);
    // Fix regained: confirmation restarts, then observations resume.
    for (int64_t k = 33; k < 38; ++k)
    {
        h.second(k);
    }
    EXPECT_EQ(h.sink.observations.size(), before + 3U);
    EXPECT_EQ(h.ref.status(), sync::reference_status::reachable);

    // Antenna disconnected: nothing at all. Holdover, then unreachable and lost.
    for (int i = 1; i <= 80; ++i)
    {
        h.ref.service(h.last_pulse + nanoseconds{i * k_s});
    }
    EXPECT_EQ(h.ref.status(), sync::reference_status::unreachable);
    EXPECT_EQ(h.ref.engine().state(), pps_state::lost);
}

TEST(pps_time_reference, flywheel_labels_mark_observations_derived)
{
    matcher_config mc;
    mc.max_flywheel = 2;
    harness h({}, mc);
    for (int64_t k = 0; k < 6; ++k)
    {
        h.second(k); // confirm association
    }
    const std::size_t before = h.sink.observations.size();
    // Two pulses without messages: flywheel labels, then one more that stays unlabelled.
    for (int64_t k = 6; k < 9; ++k)
    {
        h.second(k, true, false);
    }
    ASSERT_GE(h.sink.observations.size(), before + 2U);
    EXPECT_TRUE(h.sink.observations[before].derived);
    EXPECT_TRUE(h.sink.observations[before + 1U].derived);
    // Resume with messages: paired observations are not derived.
    h.second(9);
    h.second(10);
    h.second(11);
    EXPECT_FALSE(h.sink.observations.back().derived);
}

TEST(pps_time_reference, wrong_second_marks_reference_invalid)
{
    harness h;
    for (int64_t k = 0; k < 6; ++k)
    {
        h.second(k);
    }
    // A binary message mislabelling the next pulse by one second.
    const monotonic_time p = h.sim.pulse(6);
    (void)h.ref.on_edge(pps_capture{p, signal_edge::rising, false, 0});
    time_message m;
    m.received = p + nanoseconds{100 * k_ms};
    m.utc = realtime_time{nanoseconds{(k_utc0 + 7) * k_s}};
    m.validity = fix_validity::valid;
    h.ref.on_message(m);
    h.ref.service(p + nanoseconds{999 * k_ms});
    EXPECT_EQ(h.ref.status(), sync::reference_status::invalid);
    EXPECT_EQ(h.ref.matcher().statistics().wrong_second, 1U);
    EXPECT_EQ(h.sink.observations.size(), 4U);
    h.second(7);
    EXPECT_EQ(h.ref.status(), sync::reference_status::reachable);
    EXPECT_EQ(h.sink.observations.size(), 5U);
}

TEST(pps_time_reference, binary_messages_carry_leap_and_tai_offset)
{
    pps_reference_config rc;
    rc.trust = trust_level::local_authority;
    rc.id = 7;
    harness h(rc);
    for (int64_t k = 0; k < 5; ++k)
    {
        const monotonic_time p = h.sim.pulse(k);
        (void)h.ref.on_edge(pps_capture{p, signal_edge::rising, false, 0});
        time_message m;
        m.received = p + nanoseconds{60 * k_ms};
        m.utc = realtime_time{nanoseconds{(k_utc0 + k) * k_s}};
        m.validity = fix_validity::valid;
        m.leap = leap_indicator::none;
        m.gps_utc_valid = true;
        m.gps_minus_utc_s = 18;
        h.ref.on_message(m);
        h.ref.service(p + nanoseconds{990 * k_ms});
    }
    ASSERT_EQ(h.sink.observations.size(), 3U);
    const auto& o = h.sink.observations.back();
    EXPECT_EQ(o.source, 7);
    EXPECT_EQ(o.trust, trust_level::local_authority);
    EXPECT_TRUE(o.tai_offset_valid);
    EXPECT_EQ(o.tai_offset_s, 37);
    EXPECT_EQ(o.leap, leap_indicator::none);
}

TEST(pps_time_reference, message_only_observations_when_no_pulses)
{
    pps_reference_config rc;
    rc.emit_message_only = true;
    rc.message_latency = nanoseconds{120 * k_ms};
    rc.message_uncertainty = nanoseconds{200 * k_ms};
    harness h(rc);
    for (int64_t k = 0; k < 3; ++k)
    {
        h.second(k, false, true);
    }
    ASSERT_EQ(h.sink.observations.size(), 3U);
    const auto& o = h.sink.observations[2];
    EXPECT_EQ(o.kind, sync::reference_kind::gnss);
    EXPECT_TRUE(o.derived);
    EXPECT_EQ(o.uncertainty.count(), 200 * k_ms);
    EXPECT_EQ(o.reference.time_since_epoch().count(), (k_utc0 + 2) * k_s);
    EXPECT_EQ(o.local, h.last_pulse); // received - latency
    EXPECT_EQ(h.ref.status(), sync::reference_status::reachable);
    // Invalid messages produce nothing; off by default.
    h.second(3, false, true, 'V');
    EXPECT_EQ(h.sink.observations.size(), 3U);
    harness quiet;
    quiet.second(0, false, true);
    EXPECT_TRUE(quiet.sink.observations.empty());
}

TEST(pps_time_reference, invalid_configuration_reports_nothing)
{
    matcher_config mc;
    mc.period = nanoseconds{2 * k_s}; // disagrees with the PPS period
    harness h({}, mc);
    EXPECT_EQ(h.ref.config_status(), errc::invalid_argument);
    for (int64_t k = 0; k < 5; ++k)
    {
        h.second(k);
    }
    EXPECT_TRUE(h.sink.observations.empty());
    EXPECT_TRUE(h.sink.statuses.empty());
}

// ── external pulse reference ────────────────────────────────────

struct ext_harness
{
    explicit ext_harness(external_pulse_config c, const core::clock_reader* clk = nullptr)
        : ref(c, period_config(), window, sink, clk)
    {
    }
    static pps_config period_config()
    {
        pps_config p;
        p.period = nanoseconds{10 * k_s};
        p.tolerance = nanoseconds{k_ms};
        p.holdover_limit = nanoseconds{120 * k_s};
        return p;
    }
    monotonic_time pulse(int64_t k) const
    {
        return monotonic_time{nanoseconds{t0 + k * 10 * k_s}};
    }
    pulse_verdict edge(int64_t k)
    {
        return ref.on_edge(pps_capture{pulse(k), signal_edge::unspecified, false, 0});
    }
    int64_t t0{3 * k_s};
    std::array<pps_window_entry, 8> window{};
    recording_sink sink;
    external_pulse_reference ref;
};

TEST(external_pulse_reference, anchored_labels_follow_pulse_numbering)
{
    ext_harness h(external_pulse_config{});
    ASSERT_EQ(h.ref.config_status(), errc::ok);
    EXPECT_EQ(h.ref.anchor(1, 0, realtime_time{}), errc::stale); // nothing captured yet
    EXPECT_EQ(h.edge(0), pulse_verdict::anchored);
    EXPECT_TRUE(h.sink.observations.empty());
    EXPECT_EQ(h.ref.status(), sync::reference_status::unsynchronised);
    // Operator/master asserts pulse 0 of generation 1 marked 2026-05-28T20:26:40Z.
    EXPECT_EQ(h.ref.anchor(1, 0, realtime_time{nanoseconds{k_utc0 * k_s}}), errc::ok);
    for (int64_t k = 1; k < 5; ++k)
    {
        EXPECT_EQ(h.edge(k), pulse_verdict::accepted);
    }
    ASSERT_EQ(h.sink.observations.size(), 4U);
    const auto& o = h.sink.observations.back();
    EXPECT_EQ(o.kind, sync::reference_kind::external_pulse);
    EXPECT_EQ(o.reference.time_since_epoch().count(), (k_utc0 + 40) * k_s);
    EXPECT_EQ(o.local, h.pulse(4));
    EXPECT_EQ(h.ref.status(), sync::reference_status::reachable);
    // Train re-anchors (phase jump): the old anchor no longer applies.
    h.t0 += 3 * k_s;
    for (int64_t k = 5; k < 8; ++k)
    {
        (void)h.edge(k);
    }
    EXPECT_EQ(h.ref.engine().last_pulse().generation, 2U);
    EXPECT_EQ(h.sink.observations.size(), 4U);
    EXPECT_EQ(h.ref.anchor(1, 0, realtime_time{}), errc::stale);
    // Silence: lost and unreachable.
    h.ref.service(h.pulse(30));
    EXPECT_EQ(h.ref.status(), sync::reference_status::unreachable);
}

TEST(external_pulse_reference, clock_labels_only_when_synchronised_within_bound)
{
    fake_clock clk;
    // Pulses mark realtime multiples of 10 s + 2 s; the local clock is 3 s off but claims
    // max_error 3.5 s, below 0.4 period: the nearest grid point is still the right one.
    clk.offset = nanoseconds{k_utc0 * k_s - 3 * k_s + 2 * k_s + 3 * k_s};
    clk.q.state = sync_state::synchronised;
    clk.q.max_error = nanoseconds{3'500 * k_ms};
    external_pulse_config c;
    c.phase = nanoseconds{2 * k_s};
    c.max_clock_error = nanoseconds{5 * k_s};
    ext_harness h(c, &clk);
    for (int64_t k = 0; k < 3; ++k)
    {
        (void)h.edge(k);
    }
    ASSERT_EQ(h.sink.observations.size(), 3U);
    EXPECT_EQ(h.sink.observations[2].reference.time_since_epoch().count(),
              (k_utc0 + 2 + 20) * k_s);
    // Clock no longer good enough: no labels.
    clk.q.max_error = nanoseconds{4'500 * k_ms};
    (void)h.edge(3);
    clk.q.max_error = nanoseconds{k_ms};
    clk.q.state = sync_state::holdover;
    (void)h.edge(4);
    EXPECT_EQ(h.sink.observations.size(), 3U);
    EXPECT_EQ(h.ref.status(), sync::reference_status::unsynchronised);
    // Labelling from the clock disabled by configuration.
    clk.q.state = sync_state::synchronised;
    ext_harness off(external_pulse_config{}, &clk);
    (void)off.edge(0);
    EXPECT_TRUE(off.sink.observations.empty());
    // Invalid phase.
    external_pulse_config bad;
    bad.phase = nanoseconds{10 * k_s};
    ext_harness b(bad);
    EXPECT_EQ(b.ref.config_status(), errc::invalid_argument);
    EXPECT_EQ(b.edge(0), pulse_verdict::spurious);
}

} // namespace
} // namespace chronos::gnss
