// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/servo.hpp"
#include "chronos/discipline/slewer.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace chronos::discipline
{
namespace
{

using namespace std::chrono_literals;

struct servo_vector
{
    char op;
    int64_t local;
    int64_t offset;
    bool hold;
    servo_action action;
    int64_t frequency;
    int64_t phase;
};

struct slewer_vector
{
    char op;
    int64_t now;
    int64_t arg;
    bool at_max;
    int64_t query;
    int64_t pending_now;
    int64_t applied_now;
    int64_t applied_query;
    int64_t output;
    int64_t stop;
};

#include "discipline_vectors.inc"

constexpr int64_t k_ppb = frequency_offset::k_scale;

servo_output feed(pi_servo& s, nanoseconds local, nanoseconds offset, bool hold = false)
{
    return s.update(servo_input{local, offset, hold});
}

// ── reference model agreement ───────────────────────────────────

TEST(servo, matches_independent_python_model_bit_for_bit)
{
    ASSERT_EQ(pi_servo::validate(k_vector_servo_config), errc::ok);
    pi_servo s(k_vector_servo_config);
    s.reset(frequency_offset{}, false);
    std::size_t n = 0;
    for (const servo_vector& v : k_servo_vectors)
    {
        if (v.op == 'S')
        {
            s.notify_step();
            continue;
        }
        const servo_output out = feed(s, nanoseconds{v.local}, nanoseconds{v.offset}, v.hold);
        ASSERT_EQ(out.action, v.action) << "vector " << n;
        ASSERT_EQ(out.frequency.scaled_ppb, v.frequency) << "vector " << n;
        ASSERT_EQ(out.phase.count(), v.phase) << "vector " << n;
        ++n;
    }
    EXPECT_GT(n, 250U);
}

TEST(slewer, matches_independent_python_model_bit_for_bit)
{
    slewer s(k_vector_slewer_config);
    std::size_t n = 0;
    for (const slewer_vector& v : k_slewer_vectors)
    {
        const nanoseconds now{v.now};
        switch (v.op)
        {
            case 'R': s.reset(now, frequency_offset{v.arg}); continue;
            case 'P': s.set_pending(now, nanoseconds{v.arg}, v.at_max); break;
            case 'B': s.set_base(now, frequency_offset{v.arg}); break;
            default: s.settle(now); break;
        }
        ASSERT_EQ(s.pending_at(now).count(), v.pending_now) << "vector " << n;
        ASSERT_EQ(s.applied_at(now).count(), v.applied_now) << "vector " << n;
        ASSERT_EQ(s.applied_at(nanoseconds{v.query}).count(), v.applied_query) << "vector " << n;
        ASSERT_EQ(s.output().scaled_ppb, v.output) << "vector " << n;
        const int64_t stop = (s.next_event() == nanoseconds::max()) ? -1 : s.next_event().count();
        ASSERT_EQ(stop, v.stop) << "vector " << n;
        ++n;
    }
    EXPECT_GT(n, 300U);
}

// ── servo behaviour ─────────────────────────────────────────────

TEST(servo, validates_configuration)
{
    servo_config c{};
    EXPECT_EQ(pi_servo::validate(c), errc::ok);
    c.time_constant_s = 0;
    EXPECT_EQ(pi_servo::validate(c), errc::invalid_argument);
    c = servo_config{};
    c.time_constant_s = k_max_time_constant_s + 1U;
    EXPECT_EQ(pi_servo::validate(c), errc::invalid_argument);
    c = servo_config{};
    c.acquisition_samples = 1;
    EXPECT_EQ(pi_servo::validate(c), errc::invalid_argument);
    c.acquisition_samples = k_max_acquisition_samples + 1U;
    EXPECT_EQ(pi_servo::validate(c), errc::invalid_argument);
    c = servo_config{};
    c.acquisition_min_span = 0ns;
    EXPECT_EQ(pi_servo::validate(c), errc::invalid_argument);
    c = servo_config{};
    c.max_frequency = frequency_offset{};
    EXPECT_EQ(pi_servo::validate(c), errc::invalid_argument);
}

TEST(servo, acquisition_fit_measures_frequency_error_exactly_without_noise)
{
    // Offsets growing 50 us per second: the local clock is 50 ppm slow.
    pi_servo s(servo_config{32, frequency_offset::from_ppb(500'000), 4, 3s});
    s.reset(frequency_offset{}, false);
    for (int64_t k = 0; k < 3; ++k)
    {
        EXPECT_EQ(feed(s, nanoseconds{k * 1'000'000'000}, nanoseconds{k * 50'000}).action,
                  servo_action::collected);
    }
    const servo_output out = feed(s, 3s, 150'000ns);
    EXPECT_EQ(out.action, servo_action::acquired);
    EXPECT_EQ(out.frequency.scaled_ppb, 50'000 * k_ppb);
    EXPECT_EQ(out.phase, 150'000ns);
    EXPECT_EQ(s.mode(), servo_mode::tracking);
}

TEST(servo, acquisition_thins_samples_until_the_minimum_span_is_reached)
{
    pi_servo s(servo_config{32, frequency_offset::from_ppb(500'000), 3, 10s});
    s.reset(frequency_offset{}, false);
    servo_output out{};
    int64_t k = 0;
    for (; k < 100; ++k)
    {
        out = feed(s, nanoseconds{k * 1'000'000'000}, nanoseconds{-k * 7'000});
        if (out.action == servo_action::acquired)
        {
            break;
        }
    }
    EXPECT_EQ(k, 10);
    EXPECT_EQ(out.frequency.scaled_ppb, -7'000 * k_ppb);
}

TEST(servo, ignores_samples_that_are_not_newer)
{
    pi_servo s(servo_config{32, frequency_offset::from_ppb(500'000), 2, 1s});
    s.reset(frequency_offset{}, true);
    EXPECT_EQ(feed(s, 5s, 10ns).action, servo_action::updated);
    EXPECT_EQ(feed(s, 5s, 10ns).action, servo_action::ignored);
    EXPECT_EQ(feed(s, 4s, 10ns).action, servo_action::ignored);
}

TEST(servo, known_frequency_skips_acquisition_and_first_sample_only_sets_phase)
{
    pi_servo s(servo_config{32, frequency_offset::from_ppb(500'000), 4, 16s});
    s.reset(frequency_offset::from_ppb(1234), true);
    const servo_output out = feed(s, 10s, 1'000'000ns);
    EXPECT_EQ(out.action, servo_action::updated);
    EXPECT_EQ(out.frequency, frequency_offset::from_ppb(1234));
    EXPECT_EQ(out.phase, 1'000'000ns);
}

TEST(servo, integral_gain_matches_design_in_dense_and_sparse_regimes)
{
    // Dense: offset * mu / (4 tau^2): 1 ms, 1 s, tau 32 s -> 1e-3 / 4096 = 244.140625 ppb.
    EXPECT_EQ(pi_servo::integral_step(1'000'000, 1'000'000'000, 32), 16'000'000);
    // Sparse: offset / (4 mu): 1 ms over 64 s -> 3906.25 ppb.
    EXPECT_EQ(pi_servo::integral_step(1'000'000, 64'000'000'000, 16), 256'000'000);
    // The two branches meet at mu == tau.
    const int64_t at_tau = pi_servo::integral_step(-1'000'000, 16'000'000'000, 16);
    const int64_t past_tau = pi_servo::integral_step(-1'000'000, 16'000'000'001, 16);
    EXPECT_LE(past_tau - at_tau, 1);
    EXPECT_GE(past_tau - at_tau, 0);
}

TEST(servo, frequency_is_clamped_and_hold_freezes_the_integral)
{
    pi_servo s(servo_config{1, frequency_offset::from_ppb(100'000), 2, 1s});
    s.reset(frequency_offset{}, true);
    EXPECT_EQ(feed(s, 1s, 0ns).action, servo_action::updated);
    servo_output out = feed(s, 2s, 10'000'000'000ns);
    EXPECT_EQ(out.frequency, frequency_offset::from_ppb(100'000));
    out = feed(s, 3s, -1'000'000ns, true);
    EXPECT_EQ(out.frequency, frequency_offset::from_ppb(100'000));
    out = feed(s, 4s, -1'000'000ns);
    EXPECT_LT(out.frequency, frequency_offset::from_ppb(100'000));
}

TEST(servo, step_notification_skips_one_integral_and_restarts_acquisition)
{
    pi_servo s(servo_config{8, frequency_offset::from_ppb(500'000), 2, 1s});
    s.reset(frequency_offset{}, true);
    EXPECT_EQ(feed(s, 1s, 0ns).action, servo_action::updated);
    s.notify_step();
    EXPECT_EQ(feed(s, 2s, 5'000'000ns).frequency, frequency_offset{});
    s.reset(frequency_offset{}, false);
    EXPECT_EQ(feed(s, 3s, 0ns).action, servo_action::collected);
    s.notify_step();
    EXPECT_EQ(feed(s, 4s, 1000ns).action, servo_action::collected);
}

// ── slewer behaviour ────────────────────────────────────────────

slewer make_slewer(uint32_t tau, int64_t max_slew_ppb, int64_t clock_max_ppb)
{
    return slewer(slewer_config{tau, frequency_offset::from_ppb(max_slew_ppb),
                                frequency_offset::from_ppb(clock_max_ppb)});
}

TEST(slewer, proportional_slew_stops_exactly_when_the_phase_is_used_up)
{
    slewer s = make_slewer(10, 500'000, 500'000);
    s.reset(0ns, frequency_offset::from_ppb(20));
    s.set_pending(0ns, 1'000'000ns); // 1 ms over tau 10 s -> 100 ppm for 10 s
    EXPECT_EQ(s.slew_rate(), frequency_offset::from_ppb(100'000));
    EXPECT_EQ(s.output(), frequency_offset::from_ppb(100'020));
    EXPECT_EQ(s.next_event(), 10s);
    EXPECT_EQ(s.pending_at(5s), 500'000ns);
    s.settle(9s);
    EXPECT_EQ(s.slew_rate(), frequency_offset::from_ppb(100'000));
    s.settle(10s);
    EXPECT_EQ(s.slew_rate(), frequency_offset{});
    EXPECT_EQ(s.pending_at(10s), 0ns);
    EXPECT_EQ(s.applied_at(10s), 1'000'000ns);
    EXPECT_EQ(s.applied_at(5s), 500'000ns);
    EXPECT_EQ(s.output(), frequency_offset::from_ppb(20));
    EXPECT_EQ(s.next_event(), nanoseconds::max());
}

TEST(slewer, limits_rate_and_reports_saturation)
{
    slewer s = make_slewer(1, 500'000, 500'000);
    s.reset(0ns, frequency_offset::from_ppb(-100'000));
    s.set_pending(0ns, -1'000'000'000ns);
    // Requested -1 s/s, limited to -500 ppm by max_slew, then to -400 ppm by the clock range.
    EXPECT_EQ(s.output(), frequency_offset::from_ppb(-500'000));
    EXPECT_EQ(s.slew_rate(), frequency_offset::from_ppb(-400'000));
    EXPECT_TRUE(s.take_saturated());
    EXPECT_FALSE(s.take_saturated());
    EXPECT_EQ(s.next_event(), 2500s);
}

TEST(slewer, late_settle_overshoots_by_exactly_the_lateness)
{
    slewer s = make_slewer(10, 500'000, 500'000);
    s.reset(0ns, frequency_offset{});
    s.set_pending(0ns, 1'000'000ns);
    s.settle(12s); // 2 s late at 100 ppm
    EXPECT_EQ(s.pending_at(12s), -200'000ns);
    EXPECT_EQ(s.slew_rate(), frequency_offset{});
}

TEST(slewer, max_rate_mode_is_adjtime_like)
{
    slewer s = make_slewer(10, 500'000, 500'000);
    s.reset(0ns, frequency_offset{});
    s.set_pending(0ns, 2'000'000ns, true);
    EXPECT_EQ(s.slew_rate(), frequency_offset::from_ppb(500'000));
    EXPECT_EQ(s.next_event(), 4s);
    EXPECT_FALSE(s.take_saturated());
}

} // namespace
} // namespace chronos::discipline
