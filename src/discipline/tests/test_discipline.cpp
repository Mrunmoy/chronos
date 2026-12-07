// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/discipline.hpp"
#include "sim_bench.hpp"

#include <gtest/gtest.h>

namespace chronos::discipline
{
namespace
{

using namespace std::chrono_literals;
using sync::reference_status;
using test::k_ns;
using test::k_utc0;
using test::sim_bench;

discipline_config fast_config()
{
    discipline_config c{};
    c.time_constant_s = 8;
    c.acquisition_samples = 4;
    c.acquisition_min_span = 4s;
    c.reference_timeout = 10s;
    c.max_sample_age = 10s;
    c.stepout = 30s;
    c.target_max_error = 10ms;
    return c;
}

sim_bench<4>::options opts(discipline_config c = fast_config(), double ppb = 0.0)
{
    sim_bench<4>::options o{};
    o.cfg = c;
    o.oscillator_ppb = [ppb](double) { return ppb; };
    return o;
}

// Deliver one sample per second from reference 1 for @p seconds.
void feed(sim_bench<4>& b, int64_t seconds, double error_ns = 0.0, sync::reference_id id = 1,
          trust_level trust = trust_level::authenticated)
{
    b.run_until(b.true_ns() + seconds * k_ns, k_ns,
                [&](sim_bench<4>& s) { s.deliver(s.observation(id, error_ns, 1us, trust)); });
}

// ── configuration and start-up ──────────────────────────────────

TEST(discipline, rejects_unusable_configuration)
{
    discipline_config c = fast_config();
    c.panic_threshold = c.step_threshold;
    EXPECT_EQ(sim_bench<4>(opts(c)).init_result(), errc::invalid_argument);
    c = fast_config();
    c.time_constant_s = 0;
    EXPECT_EQ(sim_bench<4>(opts(c)).init_result(), errc::invalid_argument);
    c = fast_config();
    c.outlier_mad_multiplier = 0;
    EXPECT_EQ(sim_bench<4>(opts(c)).init_result(), errc::invalid_argument);
    EXPECT_EQ(sim_bench<4>(opts()).init_result(), errc::ok);
}

TEST(discipline, starts_uninitialised_and_untrusted)
{
    sim_bench<4> b(opts());
    const clock_quality q = b.tk.quality();
    EXPECT_EQ(q.state, sync_state::uninitialised);
    EXPECT_EQ(q.trust, trust_level::untrusted);
    EXPECT_EQ(q.max_error, nanoseconds::max());
    EXPECT_EQ(b.engine().status().state, sync_state::uninitialised);
}

TEST(discipline, rtc_initialised_clock_starts_unsynchronised)
{
    auto o = opts();
    o.start_with_rtc = true;
    sim_bench<4> b(o);
    EXPECT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(b.tk.quality().trust, trust_level::untrusted);
}

TEST(discipline, first_sample_steps_realtime_and_acquires)
{
    sim_bench<4> b(opts(fast_config(), 20'000.0));
    feed(b, 1);
    EXPECT_EQ(b.engine().stats().steps, 1U);
    EXPECT_LT(std::llabs(b.realtime_error()), 1'000'000);
    EXPECT_EQ(b.tk.quality().state, sync_state::acquiring);
    EXPECT_EQ(b.tk.quality().trust, trust_level::authenticated);
    EXPECT_EQ(b.tk.quality().stratum, 1);
    feed(b, 60);
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.tk.quality().stratum, 1);
    EXPECT_EQ(b.engine().status().servo, servo_mode::tracking);
    EXPECT_LT(std::llabs(b.realtime_error()), 20'000);
    EXPECT_EQ(b.monotonic_violations, 0U);
    EXPECT_GE(b.engine().status().convergence_time, 0ns);
}

TEST(discipline, published_stratum_follows_selected_sample_and_holdover)
{
    discipline_config c = fast_config();
    c.holdover_max_duration = 120s;
    sim_bench<4> b(opts(c, 5'000.0));
    EXPECT_EQ(b.tk.quality().stratum, 16);
    b.run_until(b.true_ns() + 40 * k_ns, k_ns,
                [](sim_bench<4>& s)
                {
                    auto o = s.observation(1, 0.0, 1us, trust_level::authenticated);
                    o.stratum = 3;
                    s.deliver(o);
                });
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.tk.quality().stratum, 3);
    // Silence past reference_timeout: holdover keeps the last stratum.
    b.run_until(b.true_ns() + 15 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.quality().state, sync_state::holdover);
    EXPECT_EQ(b.tk.quality().stratum, 3);
    b.run_until(b.true_ns() + 130 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(b.tk.quality().stratum, 16);
}

// Product decision (CHR-SEC-004): sync state and trust are independent. Holdover means
// "reference lost, coasting on last frequency"; trust still names the last accepted
// reference class. Trust drops to untrusted only when holdover expires (unsynchronised).
TEST(discipline, holdover_retains_last_trust_until_expiry)
{
    discipline_config c = fast_config();
    c.holdover_max_duration = 120s;
    sim_bench<4> b(opts(c, 5'000.0));
    b.run_until(b.true_ns() + 40 * k_ns, k_ns, [](sim_bench<4>& s)
                { s.deliver(s.observation(1, 0.0, 1us, trust_level::authenticated)); });
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.tk.quality().trust, trust_level::authenticated);
    b.run_until(b.true_ns() + 15 * k_ns, k_ns, {});
    ASSERT_EQ(b.tk.quality().state, sync_state::holdover);
    EXPECT_EQ(b.tk.quality().trust, trust_level::authenticated);
    b.run_until(b.true_ns() + 130 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(b.tk.quality().trust, trust_level::untrusted);
}

// ── validation ──────────────────────────────────────────────────

TEST(discipline, observation_delay_is_diagnostic_only)
{
    // time_observation::delay means round-trip for NTP and one-way for PTP; the engine must
    // bound and weigh samples by uncertainty alone, so the delay value changes nothing.
    sim_bench<4> a(opts(fast_config(), 5'000.0));
    sim_bench<4> b(opts(fast_config(), 5'000.0));
    const auto run = [](sim_bench<4>& bench, nanoseconds delay)
    {
        bench.run_until(bench.true_ns() + 40 * k_ns, k_ns,
                        [&](sim_bench<4>& s)
                        {
                            auto o = s.observation(1, 0.0, 1us, trust_level::authenticated);
                            o.delay = delay;
                            s.deliver(o);
                        });
    };
    run(a, 0ns);
    run(b, 3s);
    EXPECT_EQ(a.engine().stats().rejected_malformed, 0U);
    EXPECT_EQ(b.engine().stats().rejected_malformed, 0U);
    EXPECT_EQ(a.engine().stats().steps, b.engine().stats().steps);
    EXPECT_EQ(a.realtime_error(), b.realtime_error());
    EXPECT_EQ(a.tk.quality().max_error, b.tk.quality().max_error);
}

TEST(discipline, rejects_malformed_stale_untrusted_and_replayed_observations)
{
    sim_bench<4> b(opts());
    b.advance(20 * k_ns);
    auto o = b.observation(1, 0, 1us);
    o.uncertainty = -1ns;
    b.deliver(o);
    EXPECT_EQ(b.engine().stats().rejected_malformed, 1U);

    o = b.observation(1, 0, 1us);
    o.local += 1s; // in the future
    b.deliver(o);
    EXPECT_EQ(b.engine().stats().rejected_malformed, 2U);

    o = b.observation(1, 0, 1us);
    o.local -= 11s;
    b.deliver(o);
    EXPECT_EQ(b.engine().stats().rejected_stale, 1U);

    b.deliver(b.observation(1, 0, 1us, trust_level::untrusted));
    EXPECT_EQ(b.engine().stats().rejected_untrusted, 1U);

    o = b.observation(1, 0, 1us);
    o.stratum = 16;
    b.deliver(o);
    EXPECT_EQ(b.engine().stats().rejected_unsynchronised, 1U);

    o = b.observation(1, 0, 1us);
    o.uncertainty = 20s;
    b.deliver(o);
    EXPECT_EQ(b.engine().stats().rejected_error_bound, 1U);

    o = b.observation(1, 0, 1us);
    b.deliver(o);
    EXPECT_EQ(b.engine().stats().accepted, 1U);
    b.deliver(o); // replay of the same local instant
    EXPECT_EQ(b.engine().stats().rejected_stale, 2U);
    EXPECT_EQ(b.tk.quality().state, sync_state::acquiring);
}

TEST(discipline, unsynchronised_reference_status_blocks_samples)
{
    sim_bench<4> b(opts());
    b.engine().on_reference_status(1, reference_status::unsynchronised);
    b.advance(k_ns);
    b.deliver(b.observation(1, 0, 1us));
    EXPECT_EQ(b.engine().stats().rejected_unsynchronised, 1U);
    EXPECT_EQ(b.tk.quality().state, sync_state::uninitialised);
}

TEST(discipline, never_upgrades_trust_beyond_the_reference_limit)
{
    sim_bench<4> b(opts());
    ASSERT_EQ(
        b.engine().register_reference(1, sync::reference_kind::sntp, trust_level::unauthenticated),
        errc::ok);
    feed(b, 30, 0.0, 1, trust_level::local_authority);
    EXPECT_EQ(b.tk.quality().trust, trust_level::unauthenticated);
    EXPECT_EQ(b.engine().references()[0].kind, sync::reference_kind::sntp);
}

TEST(discipline, table_full_evicts_only_unusable_unpinned_entries)
{
    sim_bench<4> b(opts());
    feed(b, 2, 0.0, 1);
    for (sync::reference_id id = 2; id <= 4; ++id)
    {
        b.deliver(b.observation(id, 0, 1us));
    }
    b.advance(k_ns / 10);
    b.deliver(b.observation(5, 0, 1us));
    EXPECT_EQ(b.engine().stats().table_full, 1U);
    // Reference 3 goes away; a newcomer may now take its slot.
    b.engine().on_reference_status(3, reference_status::unreachable);
    b.advance(k_ns / 10);
    b.deliver(b.observation(5, 0, 1us));
    EXPECT_EQ(b.engine().stats().table_full, 1U);
    bool has5 = false;
    bool has3 = false;
    for (const reference_entry& e : b.engine().references())
    {
        has5 = has5 || (e.in_use && e.id == 5);
        has3 = has3 || (e.in_use && e.id == 3);
    }
    EXPECT_TRUE(has5);
    EXPECT_FALSE(has3);
    EXPECT_EQ(b.engine().remove_reference(5), errc::ok);
    EXPECT_EQ(b.engine().remove_reference(5), errc::not_found);
}

// ── steps, panic, spikes ────────────────────────────────────────

TEST(discipline, panic_offset_faults_without_touching_the_clock)
{
    sim_bench<4> b(opts());
    feed(b, 30);
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    const uint32_t gen = b.tk.realtime_generation();
    feed(b, 1, 2000.0 * 1e9);
    EXPECT_GE(b.engine().stats().rejected_outlier + b.engine().stats().rejected_panic, 1U);
    // Make the jump persistent so the outlier filter lets it through to the panic check.
    feed(b, 6, 2000.0 * 1e9);
    EXPECT_GE(b.engine().stats().rejected_panic, 1U);
    EXPECT_EQ(b.tk.quality().state, sync_state::faulted);
    EXPECT_EQ(b.tk.quality().trust, trust_level::untrusted);
    EXPECT_EQ(b.tk.realtime_generation(), gen);
    EXPECT_LT(std::llabs(b.realtime_error()), 1'000'000);
    // The reference recovers: the fault clears.
    feed(b, 12, 0.0);
    EXPECT_NE(b.tk.quality().state, sync_state::faulted);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

TEST(discipline, panic_on_first_set_refuses_initial_time)
{
    discipline_config c = fast_config();
    c.panic_on_first_set = true;
    sim_bench<4> b(opts(c));
    feed(b, 1);
    EXPECT_EQ(b.engine().stats().steps, 0U);
    EXPECT_EQ(b.tk.quality().state, sync_state::faulted);
}

TEST(discipline, isolated_large_offset_is_a_spike_and_persistent_one_steps_after_stepout)
{
    discipline_config c = fast_config();
    c.steps = step_mode::always;
    c.outlier_floor = 10s; // isolate the stepout logic from the outlier gate
    sim_bench<4> b(opts(c));
    feed(b, 40);
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    const uint32_t steps = b.engine().stats().steps;
    feed(b, 1, 500e6); // one 500 ms spike
    EXPECT_EQ(b.engine().stats().spikes, 1U);
    EXPECT_EQ(b.engine().stats().steps, steps);
    feed(b, 5);
    // A genuine 500 ms change persists beyond the 30 s stepout and is stepped.
    feed(b, 25, 500e6);
    EXPECT_EQ(b.engine().stats().steps, steps);
    feed(b, 10, 500e6);
    EXPECT_EQ(b.engine().stats().steps, steps + 1U);
    feed(b, 5, 500e6);
    EXPECT_LT(std::llabs(b.realtime_error() - 500'000'000), 1'000'000);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

TEST(discipline, step_mode_never_slews_large_initial_offset_from_rtc)
{
    discipline_config c = fast_config();
    c.steps = step_mode::never;
    auto o = opts(c);
    o.start_with_rtc = true;
    o.rtc_error = 300ms;
    sim_bench<4> b(o);
    feed(b, 10);
    EXPECT_EQ(b.engine().stats().steps, 0U);
    const int64_t before = b.realtime_error();
    feed(b, 100);
    const int64_t after = b.realtime_error();
    EXPECT_LT(std::llabs(after), std::llabs(before));
    // At most 500 ppm of slew: 300 ms needs at least 600 s.
    EXPECT_GT(std::llabs(after), 200'000'000);
    feed(b, 700);
    EXPECT_LT(std::llabs(b.realtime_error()), 1'000'000);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

TEST(discipline, backward_steps_can_be_forbidden)
{
    discipline_config c = fast_config();
    c.allow_backward_step = false;
    auto o = opts(c);
    o.start_with_rtc = true;
    o.rtc_error = 200ms; // realtime ahead: correcting it means moving backwards
    sim_bench<4> b(o);
    feed(b, 5);
    EXPECT_EQ(b.engine().stats().steps, 0U);
    auto o2 = opts(fast_config());
    o2.start_with_rtc = true;
    o2.rtc_error = 200ms;
    sim_bench<4> b2(o2);
    feed(b2, 5);
    EXPECT_EQ(b2.engine().stats().steps, 1U);
}

// ── selection ───────────────────────────────────────────────────

TEST(discipline, rejects_falseticker_among_three_references)
{
    sim_bench<4> b(opts());
    b.run_until(60 * k_ns, k_ns,
                [](sim_bench<4>& s)
                {
                    s.deliver(s.observation(1, 1000, 50us));
                    s.deliver(s.observation(2, -1000, 50us));
                    s.deliver(s.observation(3, 40e6, 50us)); // 40 ms off
                });
    const discipline_status st = b.engine().status();
    EXPECT_TRUE(st.has_selection);
    EXPECT_NE(st.selected, 3U);
    EXPECT_GE(b.engine().stats().falsetickers, 1U);
    EXPECT_EQ(b.engine().references()[2].health, reference_health::falseticker);
    EXPECT_LT(std::llabs(b.realtime_error()), 200'000);
}

TEST(discipline, two_disagreeing_equal_references_fault_but_trust_breaks_the_tie)
{
    sim_bench<4> b(opts());
    b.run_until(30 * k_ns, k_ns,
                [](sim_bench<4>& s)
                {
                    s.deliver(s.observation(1, 0, 50us));
                    s.deliver(s.observation(2, 40e6, 50us));
                });
    EXPECT_EQ(b.tk.quality().state, sync_state::faulted);
    EXPECT_GE(b.engine().stats().inconsistent, 1U);

    sim_bench<4> c(opts());
    c.run_until(40 * k_ns, k_ns,
                [](sim_bench<4>& s)
                {
                    s.deliver(s.observation(1, 400e6, 50us, trust_level::unauthenticated));
                    s.deliver(s.observation(2, 0, 50us, trust_level::local_authority,
                                            sync::reference_kind::pps));
                });
    EXPECT_EQ(c.engine().status().selected, 2U);
    EXPECT_EQ(c.tk.quality().trust, trust_level::local_authority);
    EXPECT_LT(std::llabs(c.realtime_error()), 100'000);
}

TEST(discipline, prefers_higher_trust_and_replaces_failed_selection)
{
    sim_bench<4> b(opts());
    b.run_until(30 * k_ns, k_ns,
                [](sim_bench<4>& s)
                {
                    s.deliver(s.observation(1, 0, 20us, trust_level::unauthenticated));
                    s.deliver(s.observation(2, 0, 200us, trust_level::authenticated));
                });
    EXPECT_EQ(b.engine().status().selected, 2U);
    b.engine().on_reference_status(2, reference_status::denied);
    EXPECT_EQ(b.engine().status().selected, 1U);
    EXPECT_EQ(b.engine().stats().selection_changes, 2U); // 1 -> 2 (trust), 2 -> 1 (denied)
    EXPECT_EQ(b.engine().references()[1].health, reference_health::unreachable);
}

// ── holdover ────────────────────────────────────────────────────

TEST(discipline, holdover_on_loss_then_unsynchronised_then_resumes_without_step)
{
    discipline_config c = fast_config();
    c.holdover_max_duration = 120s;
    sim_bench<4> b(opts(c, 30'000.0));
    feed(b, 120);
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    const uint32_t steps = b.engine().stats().steps;
    // Reference silent.
    b.run_until(b.true_ns() + 15 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.quality().state, sync_state::holdover);
    EXPECT_EQ(b.engine().stats().holdover_entries, 1U);
    const nanoseconds e1 = b.tk.quality().max_error;
    b.run_until(b.true_ns() + 30 * k_ns, k_ns, {});
    EXPECT_GT(b.tk.quality().max_error, e1);
    EXPECT_LE(std::llabs(b.realtime_error()), b.tk.quality().max_error.count());
    b.run_until(b.true_ns() + 120 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(b.tk.quality().trust, trust_level::untrusted);
    EXPECT_EQ(b.engine().stats().holdover_expiries, 1U);
    feed(b, 30);
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.engine().stats().steps, steps);
    EXPECT_EQ(b.monotonic_violations, 0U);
}

TEST(discipline, acquisition_interrupted_by_loss_is_unsynchronised_not_holdover)
{
    sim_bench<4> b(opts());
    feed(b, 2);
    b.run_until(b.true_ns() + 15 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(b.engine().stats().holdover_entries, 0U);
}

// ── manual adjustment, calibration, temperature ─────────────────

TEST(discipline, slew_realtime_is_adjtime_like_and_busy_while_locked)
{
    auto o = opts();
    o.start_with_rtc = true;
    sim_bench<4> b(o);
    ASSERT_EQ(b.engine().slew_realtime(5ms), errc::ok);
    b.run_until(b.true_ns() + 5 * k_ns, k_ns, {});
    // 500 ppm * 5 s; accounting in monotonic time leaves a relative 5e-4 residue.
    EXPECT_NEAR(static_cast<double>(b.realtime_error()), 2.5e6, 2.5e3);
    b.run_until(b.true_ns() + 10 * k_ns, k_ns, {});
    EXPECT_NEAR(static_cast<double>(b.realtime_error()), 5e6, 5e3);
    feed(b, 3);
    EXPECT_EQ(b.engine().slew_realtime(5ms), errc::busy);

    sim_bench<4> u(opts());
    EXPECT_EQ(u.engine().slew_realtime(5ms), errc::invalid_state);
}

TEST(discipline, calibration_round_trip_skips_acquisition)
{
    sim_bench<4> a(opts(fast_config(), -42'000.0));
    EXPECT_EQ(a.engine().export_calibration().error(), errc::unsynchronised);
    feed(a, 200);
    const result<calibration_record> rec = a.engine().export_calibration();
    ASSERT_TRUE(rec.has_value());
    EXPECT_NEAR(static_cast<double>(rec.value().frequency.scaled_ppb) / 65536.0, 42'000.0, 50.0);
    EXPECT_GT(rec.value().timestamp.time_since_epoch().count(), k_utc0);

    sim_bench<4> b(opts(fast_config(), -42'000.0));
    ASSERT_EQ(b.engine().import_calibration(rec.value()), errc::ok);
    EXPECT_EQ(b.tk.frequency(), rec.value().frequency);
    feed(b, 1);
    EXPECT_EQ(b.engine().status().servo, servo_mode::tracking);
    feed(b, 10);
    EXPECT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.engine().import_calibration(rec.value()), errc::invalid_state);

    calibration_record bad = rec.value();
    bad.frequency = frequency_offset::from_ppb(900'000);
    sim_bench<4> c(opts());
    EXPECT_EQ(c.engine().import_calibration(bad), errc::out_of_range);
}

class fake_sensor final : public temperature_sensor
{
public:
    result<int32_t> read_mdegc() noexcept override
    {
        if (fail)
        {
            return errc::unavailable;
        }
        return value;
    }
    int32_t value{25'000};
    bool fail{false};
};

TEST(discipline, temperature_model_correction_is_applied_and_bounded)
{
    temperature_model m{};
    m.reference_mdegc = 25'000;
    m.linear_per_degc = frequency_offset::from_ppb(-100).scaled_ppb;
    m.quadratic_per_degc2 = frequency_offset::from_ppb(35).scaled_ppb;
    m.max_correction = frequency_offset::from_ppb(10'000);
    EXPECT_EQ(m.correction(25'000), frequency_offset{});
    EXPECT_EQ(m.correction(35'000), frequency_offset::from_ppb(-1000 + 3500));
    EXPECT_EQ(m.correction(15'000), frequency_offset::from_ppb(1000 + 3500));
    EXPECT_EQ(m.correction(-100'000), frequency_offset::from_ppb(10'000));

    auto o = opts();
    o.start_with_rtc = true;
    sim_bench<4> b(o);
    fake_sensor s;
    s.value = 35'000;
    b.engine().set_temperature_compensation(&s, m);
    b.service_if_due();
    b.run_until(b.true_ns() + 2 * k_ns, k_ns, {});
    EXPECT_EQ(b.tk.frequency(), frequency_offset::from_ppb(2500));
    EXPECT_EQ(b.engine().status().temperature_correction, frequency_offset::from_ppb(2500));
    s.fail = true;
    b.run_until(b.true_ns() + 2 * k_ns, k_ns, {});
    EXPECT_GE(b.engine().stats().temperature_errors, 1U);
    EXPECT_EQ(b.tk.frequency(), frequency_offset::from_ppb(2500));
    b.engine().set_temperature_compensation(nullptr, m);
    EXPECT_EQ(b.tk.frequency(), frequency_offset{});
}

TEST(discipline, leap_and_tai_offset_propagate_from_the_selected_reference)
{
    sim_bench<4> b(opts());
    b.run_until(20 * k_ns, k_ns,
                [](sim_bench<4>& s)
                {
                    auto o = s.observation(1, 0, 1us, trust_level::local_authority,
                                           sync::reference_kind::gnss);
                    o.tai_offset_valid = true;
                    o.tai_offset_s = 37;
                    o.leap = leap_indicator::insert;
                    s.deliver(o);
                });
    const clock_quality q = b.tk.quality();
    EXPECT_TRUE(q.tai_offset_valid);
    EXPECT_EQ(q.tai_offset_s, 37);
    EXPECT_EQ(q.leap, leap_indicator::insert);
    ASSERT_TRUE(b.tk.tai_now().has_value());
}

TEST(discipline, service_deadline_never_exceeds_the_interval)
{
    sim_bench<4> b(opts());
    feed(b, 20);
    const monotonic_time now = b.tk.monotonic_now();
    const monotonic_time next = b.engine().service();
    EXPECT_GT(next, now);
    EXPECT_LE(next - now, 1s);
}

} // namespace
} // namespace chronos::discipline
