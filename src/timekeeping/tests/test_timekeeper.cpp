// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/arithmetic.hpp"
#include "chronos/test/manual_counter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <random>

namespace chronos::timekeeping
{
namespace
{

using namespace std::chrono_literals;
using test::manual_counter;

struct fixture_parts
{
    manual_counter counter;
    core::null_lock lock;
    timekeeper tk;

    fixture_parts(uint64_t hz, uint32_t width, timekeeper_config cfg = {})
        : counter(hz, width)
        , tk(counter, lock, cfg)
    {
    }
};

int64_t exact_ns(uint64_t ticks, uint64_t hz)
{
    return static_cast<int64_t>(core::ticks_to_ns(ticks, hz).value());
}

TEST(timekeeper, rejects_update_interval_longer_than_counter_period)
{
    timekeeper_config cfg;
    cfg.max_update_interval = 200ms; // 24-bit at 168 MHz wraps in ~99.9 ms
    fixture_parts p(168'000'000, 24, cfg);
    EXPECT_EQ(p.tk.init(), errc::invalid_argument);
    cfg.max_update_interval = 50ms;
    fixture_parts q(168'000'000, 24, cfg);
    EXPECT_EQ(q.tk.init(), errc::ok);
}

// CHR-TK-010: init rejects an unusable clocksource/config before any publication.
TEST(timekeeper, rejects_zero_frequency_and_oversize_adjustment_bound)
{
    {
        fixture_parts p(0, 32);
        EXPECT_EQ(p.tk.init(), errc::invalid_argument);
    }
    {
        timekeeper_config cfg;
        cfg.max_frequency_adjust_ppm = 100'001; // hard ceiling in init()
        fixture_parts p(1'000'000, 32, cfg);
        EXPECT_EQ(p.tk.init(), errc::invalid_argument);
    }
    {
        timekeeper_config cfg;
        cfg.max_update_interval = 0ns;
        fixture_parts p(1'000'000, 32, cfg);
        EXPECT_EQ(p.tk.init(), errc::invalid_argument);
    }
    {
        fixture_parts p(1'000'000, 0);
        EXPECT_EQ(p.tk.init(), errc::invalid_argument);
    }
}

TEST(timekeeper, starts_at_zero_with_unknown_utc)
{
    fixture_parts p(1'000'000, 32);
    p.counter.set(12345);
    ASSERT_EQ(p.tk.init(), errc::ok);
    EXPECT_EQ(p.tk.monotonic_now().time_since_epoch(), 0ns);
    EXPECT_EQ(p.tk.quality().state, sync_state::uninitialised);
    EXPECT_EQ(p.tk.tai_now().error(), errc::unsynchronised);
    p.counter.advance(1'000'000);
    EXPECT_EQ(p.tk.monotonic_now().time_since_epoch(), 1s);
    EXPECT_EQ(p.tk.raw_monotonic_now().time_since_epoch(), 1s);
    EXPECT_EQ(p.tk.boottime_now().time_since_epoch(), 1s);
}

// A 24-bit 168 MHz counter (Cortex-M SysTick-like) wraps every ~0.1 s; one hour of operation
// with updates every 40 ms must track the exact elapsed time within the scale error bound.
TEST(timekeeper, narrow_counter_tracks_exact_time_across_many_wraps)
{
    timekeeper_config cfg;
    cfg.max_update_interval = 50ms;
    constexpr uint64_t hz = 168'000'000;
    fixture_parts p(hz, 24, cfg);
    ASSERT_EQ(p.tk.init(), errc::ok);
    std::mt19937_64 rng(1);
    uint64_t total = 0;
    while (total < hz * 3600U)
    {
        const uint64_t step = 1U + rng() % (hz / 25U); // up to 40 ms
        p.counter.advance(step);
        total += step;
        if ((rng() & 1U) != 0U)
        {
            p.tk.update();
        }
        else
        {
            p.tk.update();
            p.counter.advance(1);
            total += 1;
        }
    }
    const int64_t got = p.tk.monotonic_now().time_since_epoch().count();
    const int64_t want = exact_ns(total, hz);
    // Accumulation carries the fractional remainder, so only mult rounding contributes:
    // |err| <= elapsed / 2^(shift+1) + 1 ns. For 168 MHz the bound is far below 1 us/hour.
    EXPECT_LE(std::llabs(got - want), 1000) << got - want;
    EXPECT_GE(p.tk.stats().updates, 90'000U);
    EXPECT_EQ(p.tk.stats().late_updates, 0U);
}

TEST(timekeeper, late_read_beyond_fast_path_is_exact_with_64_bit_counter)
{
    timekeeper_config cfg;
    cfg.max_update_interval = 1s;
    constexpr uint64_t hz = 24'000'000;
    fixture_parts p(hz, 64, cfg);
    ASSERT_EQ(p.tk.init(), errc::ok);
    p.counter.advance(hz * 86'400U); // a whole day without update()
    const int64_t got = p.tk.monotonic_now().time_since_epoch().count();
    EXPECT_LE(std::llabs(got - exact_ns(hz * 86'400U, hz)), 100);
    p.tk.update();
    EXPECT_EQ(p.tk.stats().late_updates, 1U);
    EXPECT_LE(std::llabs(p.tk.monotonic_now().time_since_epoch().count() - got), 100);
}

TEST(timekeeper, frequency_adjustment_changes_rate_but_not_raw)
{
    constexpr uint64_t hz = 1'000'000'000;
    fixture_parts p(hz, 64);
    ASSERT_EQ(p.tk.init(), errc::ok);
    ASSERT_EQ(p.tk.set_frequency(frequency_offset::from_ppb(100'000)), errc::ok); // +100 ppm
    for (int i = 0; i < 100; ++i)
    {
        p.counter.advance(hz / 10U);
        p.tk.update();
    }
    const int64_t mono = p.tk.monotonic_now().time_since_epoch().count();
    const int64_t raw = p.tk.raw_monotonic_now().time_since_epoch().count();
    EXPECT_EQ(raw, 10'000'000'000);
    EXPECT_NEAR(static_cast<double>(mono - raw), 1'000'000.0, 2.0); // 100 ppm of 10 s
    EXPECT_EQ(p.tk.frequency(), frequency_offset::from_ppb(100'000));
    EXPECT_EQ(p.tk.set_frequency(frequency_offset::from_ppb(600'000)), errc::out_of_range);
}

TEST(timekeeper, source_frequency_change_requires_capability)
{
    fixture_parts p(1'000'000, 32);
    ASSERT_EQ(p.tk.init(), errc::ok);
    EXPECT_EQ(p.tk.set_source_frequency(2'000'000), errc::not_supported);
}

TEST(timekeeper, source_frequency_changes_keep_clocks_continuous_and_exact)
{
    using clocksource::clocksource_flags;
    manual_counter counter(48'000'000, 32,
                           clocksource_flags::stable | clocksource_flags::frequency_may_change);
    core::null_lock lock;
    timekeeper_config cfg;
    cfg.max_update_interval = 10ms;
    timekeeper tk(counter, lock, cfg);
    ASSERT_EQ(tk.init(), errc::ok);
    ASSERT_EQ(tk.set_frequency(frequency_offset::from_ppb(25'000)), errc::ok);

    // DVFS-like rate sequence; exact elapsed time accumulates per segment.
    constexpr uint64_t rates[] = {48'000'000, 12'000'000, 32'768,
                                  64'000'000, 1'000'000,  48'000'000};
    int64_t expected_raw = 0;
    int64_t last_mono = 0;
    uint64_t hz = rates[0];
    for (const uint64_t next : rates)
    {
        uint64_t segment_ticks = 0;
        if (next != hz)
        {
            const int64_t before = tk.monotonic_now().time_since_epoch().count();
            ASSERT_EQ(tk.set_source_frequency(next), errc::ok);
            // Publishing the new scale must not move any clock.
            EXPECT_EQ(tk.monotonic_now().time_since_epoch().count(), before);
            hz = next;
        }
        EXPECT_EQ(tk.resolution().count(), exact_ns(1, hz) + ((1'000'000'000U % hz) != 0U ? 1 : 0));
        for (int i = 0; i < 300; ++i)
        {
            const uint64_t step = hz / 1000U + static_cast<uint64_t>(i % 7); // ~1 ms + jitter
            counter.advance(step);
            segment_ticks += step;
            const int64_t mono = tk.monotonic_now().time_since_epoch().count();
            ASSERT_GE(mono, last_mono);
            last_mono = mono;
            if (i % 5 == 0)
            {
                tk.update();
            }
        }
        expected_raw += exact_ns(segment_ticks, hz);
    }
    tk.update();
    const int64_t raw = tk.raw_monotonic_now().time_since_epoch().count();
    // Scale rounding (mult) and one rescale per rate change bound the residual.
    EXPECT_LE(std::llabs(raw - expected_raw), 10);
    const int64_t mono = tk.monotonic_now().time_since_epoch().count();
    EXPECT_NEAR(static_cast<double>(mono - raw), static_cast<double>(raw) * 25e-6, 500.0);
}

TEST(timekeeper, source_frequency_change_rejects_rate_that_breaks_update_interval)
{
    using clocksource::clocksource_flags;
    manual_counter counter(1'000'000, 24, clocksource_flags::frequency_may_change);
    core::null_lock lock;
    timekeeper_config cfg;
    cfg.max_update_interval = 1s; // 2^24 ticks at 1 MHz is 16.7 s
    timekeeper tk(counter, lock, cfg);
    ASSERT_EQ(tk.init(), errc::ok);
    counter.advance(500'000);
    const int64_t before = tk.monotonic_now().time_since_epoch().count();
    EXPECT_EQ(tk.set_source_frequency(100'000'000), errc::invalid_argument); // wraps in 0.17 s
    EXPECT_EQ(tk.set_source_frequency(0), errc::invalid_argument);
    EXPECT_EQ(tk.monotonic_now().time_since_epoch().count(), before);
    EXPECT_EQ(tk.resolution(), 1us);
}

TEST(timekeeper, late_update_threshold_allows_counter_frequency_tolerance)
{
    constexpr uint64_t hz = 24'000'000;
    timekeeper_config cfg;
    cfg.max_update_interval = 1s;
    fixture_parts p(hz, 32, cfg);
    p.counter.mutable_info().frequency_tolerance_ppm = 100;
    ASSERT_EQ(p.tk.init(), errc::ok);
    for (int i = 0; i < 10; ++i)
    {
        p.counter.advance(hz + hz / 1'000'000U * 35U); // 1 s of a +35 ppm oscillator: on time
        p.tk.update();
    }
    EXPECT_EQ(p.tk.stats().late_updates, 0U);
    p.counter.advance(hz + hz / 1'000'000U * 150U); // beyond the 100 ppm tolerance: late
    p.tk.update();
    EXPECT_EQ(p.tk.stats().late_updates, 1U);
}

TEST(timekeeper, monotonic_never_decreases_under_random_adjustments_and_steps)
{
    constexpr uint64_t hz = 32'768;
    timekeeper_config cfg;
    cfg.max_update_interval = 2s;
    fixture_parts p(hz, 32, cfg);
    ASSERT_EQ(p.tk.init(), errc::ok);
    std::mt19937_64 rng(99);
    int64_t last_mono = 0;
    int64_t last_raw = 0;
    for (int i = 0; i < 200'000; ++i)
    {
        switch (rng() % 5U)
        {
            case 0: p.counter.advance(rng() % 3U); break;
            case 1: p.tk.update(); break;
            case 2:
            {
                const int64_t ppb = static_cast<int64_t>(rng() % 1'000'001U) - 500'000;
                ASSERT_EQ(p.tk.set_frequency(frequency_offset::from_ppb(ppb)), errc::ok);
                break;
            }
            case 3:
                ASSERT_EQ(p.tk.step_realtime(nanoseconds{
                              static_cast<int64_t>(rng() % 2'000'000'000U) - 1'000'000'000}),
                          errc::ok);
                break;
            default: p.counter.advance(rng() % 4000U); break;
        }
        const int64_t mono = p.tk.monotonic_now().time_since_epoch().count();
        const int64_t raw = p.tk.raw_monotonic_now().time_since_epoch().count();
        ASSERT_GE(mono, last_mono) << "iteration " << i;
        ASSERT_GE(raw, last_raw);
        last_mono = mono;
        last_raw = raw;
    }
}

TEST(timekeeper, realtime_steps_follow_policy_and_leave_monotonic_alone)
{
    fixture_parts p(1'000'000, 64);
    ASSERT_EQ(p.tk.init(), errc::ok);
    p.tk.set_step_policy(step_policy{false, 3600s});
    const realtime_time t0{std::chrono::seconds{1'700'000'000}};
    // The first establishment of realtime is never a policy violation.
    ASSERT_EQ(p.tk.set_realtime(t0), errc::ok);
    EXPECT_EQ(p.tk.realtime_now(), t0);
    const uint32_t gen = p.tk.realtime_generation();
    EXPECT_EQ(p.tk.step_realtime(-1s), errc::rejected);
    EXPECT_EQ(p.tk.step_realtime(7200s), errc::rejected);
    EXPECT_EQ(p.tk.stats().rejected_steps, 2U);
    ASSERT_EQ(p.tk.step_realtime(5s), errc::ok);
    EXPECT_EQ(p.tk.realtime_now(), t0 + 5s);
    EXPECT_EQ(p.tk.realtime_generation(), gen + 1U);
    EXPECT_EQ(p.tk.monotonic_now().time_since_epoch(), 0ns);
    EXPECT_EQ(p.tk.to_realtime(monotonic_time{2s}), t0 + 7s);
}

TEST(timekeeper, tai_requires_known_offset)
{
    fixture_parts p(1'000'000, 64);
    ASSERT_EQ(p.tk.init(), errc::ok);
    ASSERT_EQ(p.tk.set_realtime(realtime_time{100s}), errc::ok);
    EXPECT_EQ(p.tk.now(clock_id::tai).error(), errc::unsynchronised);
    EXPECT_EQ(p.tk.set_tai_offset(-1), errc::out_of_range);
    ASSERT_EQ(p.tk.set_tai_offset(37), errc::ok);
    EXPECT_EQ(p.tk.tai_now().value().time_since_epoch(), 137s);
    // Quality updates that omit TAI information keep the known offset.
    p.tk.set_quality(clock_quality{});
    EXPECT_EQ(p.tk.now(clock_id::tai).value(), 137s);
}

TEST(timekeeper, suspend_resume_with_running_counter_advances_boottime_only)
{
    using clocksource::clocksource_flags;
    manual_counter counter(1'000'000, 64,
                           clocksource_flags::stable | clocksource_flags::continues_in_suspend);
    core::null_lock lock;
    timekeeper tk(counter, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    ASSERT_EQ(tk.set_realtime(realtime_time{1000s}), errc::ok);
    counter.advance(1'000'000);
    ASSERT_EQ(tk.suspend(), errc::ok);
    EXPECT_EQ(tk.suspend(), errc::invalid_state);
    counter.advance(500'000);
    // Frozen while suspended.
    EXPECT_EQ(tk.monotonic_now().time_since_epoch(), 1s);
    counter.advance(9'500'000);
    ASSERT_EQ(tk.resume(), errc::ok);
    EXPECT_EQ(tk.monotonic_now().time_since_epoch(), 1s);
    EXPECT_EQ(tk.boottime_now().time_since_epoch(), 11s);
    EXPECT_EQ(tk.realtime_now().time_since_epoch(), 1011s);
    EXPECT_TRUE(tk.boottime_includes_suspend());
}

TEST(timekeeper, resume_without_sleep_information_marks_boottime_incomplete)
{
    fixture_parts p(1'000'000, 64);
    ASSERT_EQ(p.tk.init(), errc::ok);
    clock_quality q;
    q.state = sync_state::synchronised;
    q.max_error = 1ms;
    p.tk.set_quality(q);
    ASSERT_EQ(p.tk.suspend(), errc::ok);
    p.counter.advance(5'000'000);
    ASSERT_EQ(p.tk.resume(), errc::ok);
    EXPECT_FALSE(p.tk.boottime_includes_suspend());
    EXPECT_EQ(p.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(p.tk.boottime_now().time_since_epoch(), 0ns);
    // An externally measured duration (e.g. from an RTC) is accepted.
    ASSERT_EQ(p.tk.suspend(), errc::ok);
    const nanoseconds slept = 30s;
    ASSERT_EQ(p.tk.resume(&slept), errc::ok);
    EXPECT_EQ(p.tk.boottime_now().time_since_epoch(), 30s);
}

TEST(timekeeper, domain_composition_reports_overflow_and_saturates_bare_readers)
{
    fixture_parts p(1'000'000, 64);
    ASSERT_EQ(p.tk.init(), errc::ok);
    // offs_real ≈ INT64_MAX - 50; mono starts at 0.
    ASSERT_EQ(p.tk.set_realtime(realtime_time{nanoseconds{INT64_MAX - 50}}), errc::ok);
    EXPECT_EQ(p.tk.now(clock_id::realtime).value().count(), INT64_MAX - 50);
    // 100 ticks @ 1 MHz = 100 µs = 100'000 ns; mono + offs_real overflows int64.
    p.counter.advance(100);
    p.tk.update();
    EXPECT_EQ(p.tk.now(clock_id::realtime).error(), errc::overflow);
    EXPECT_EQ(p.tk.realtime_now().time_since_epoch(), nanoseconds::max());
    EXPECT_EQ(p.tk.to_realtime(monotonic_time{nanoseconds{100'000}}).time_since_epoch(),
              nanoseconds::max());

    ASSERT_EQ(p.tk.set_tai_offset(37), errc::ok);
    EXPECT_EQ(p.tk.now(clock_id::tai).error(), errc::overflow);
}

TEST(timekeeper, resume_with_sleep_bumps_realtime_generation_and_rejects_overflow)
{
    fixture_parts p(1'000'000, 64);
    ASSERT_EQ(p.tk.init(), errc::ok);
    ASSERT_EQ(p.tk.set_realtime(realtime_time{1000s}), errc::ok);
    const uint32_t gen = p.tk.realtime_generation();
    ASSERT_EQ(p.tk.suspend(), errc::ok);
    const nanoseconds slept = 5s;
    ASSERT_EQ(p.tk.resume(&slept), errc::ok);
    EXPECT_EQ(p.tk.realtime_generation(), gen + 1U);
    EXPECT_EQ(p.tk.realtime_now().time_since_epoch(), 1005s);
    EXPECT_EQ(p.tk.boottime_now().time_since_epoch(), 5s);

    ASSERT_EQ(p.tk.suspend(), errc::ok);
    const nanoseconds huge = nanoseconds::max();
    EXPECT_EQ(p.tk.resume(&huge), errc::overflow);
    EXPECT_EQ(p.tk.resume(&huge), errc::overflow); // still suspended
    const nanoseconds small = 1s;
    ASSERT_EQ(p.tk.resume(&small), errc::ok);
    EXPECT_EQ(p.tk.boottime_now().time_since_epoch(), 6s);
}

TEST(timekeeper, ticks_for_never_fires_early_and_is_tight)
{
    timekeeper_config cfg;
    cfg.max_update_interval = 50ms;
    constexpr uint64_t hz = 48'000'000;
    fixture_parts p(hz, 24, cfg);
    ASSERT_EQ(p.tk.init(), errc::ok);
    ASSERT_EQ(p.tk.set_frequency(frequency_offset::from_ppb(-37'123)), errc::ok);
    std::mt19937_64 rng(5);
    for (int i = 0; i < 20'000; ++i)
    {
        p.counter.advance(rng() % (hz / 50U));
        p.tk.update();
        const monotonic_time now = p.tk.monotonic_now();
        const monotonic_time target = now + nanoseconds{static_cast<int64_t>(rng() % 30'000'000U)};
        const tick_deadline d = p.tk.ticks_for(target);
        ASSERT_FALSE(d.clamped);
        const uint64_t base = p.counter.total();
        const uint64_t delta = (d.value.value - (base & 0xFF'FFFFU)) & 0xFF'FFFFU;
        p.counter.advance(delta);
        ASSERT_GE(p.tk.monotonic_now(), target) << i;
        if (delta > 0U)
        {
            p.counter.set(p.counter.total() - 1U);
            ASSERT_LT(p.tk.monotonic_now(), target) << i;
            p.counter.advance(1);
        }
    }
    const tick_deadline far = p.tk.ticks_for(p.tk.monotonic_now() + 10s);
    EXPECT_TRUE(far.clamped);
}

// Accelerated project/accumulate boundary: force published mono near INT64_MAX via a huge
// realtime-unrelated path — advance a 1 Hz-equivalent scale so one update adds a large ns chunk
// is impractical; instead verify late reads beyond max_delta still match exact scale math and
// that composition with huge offsets saturates (see domain_composition_*). Direct accumulate
// saturation is covered by saturating_add_u64 oracle tests; this checks the public read path
// never goes backwards when the counter jumps past the fast-path window.
TEST(timekeeper, late_projection_stays_monotonic_and_exact_across_max_delta)
{
    timekeeper_config cfg;
    cfg.max_update_interval = 10ms;
    constexpr uint64_t hz = 1'000'000;
    fixture_parts p(hz, 32, cfg);
    ASSERT_EQ(p.tk.init(), errc::ok);
    p.counter.advance(5'000); // 5 ms
    p.tk.update();
    const auto mid = p.tk.monotonic_now();
    // Jump well past 2x max_update_interval (fast path ceiling) without an update.
    p.counter.advance(100'000); // +100 ms
    const auto late = p.tk.monotonic_now();
    EXPECT_GT(late, mid);
    EXPECT_EQ(late.time_since_epoch(), mid.time_since_epoch() + 100ms);
    p.tk.update();
    EXPECT_EQ(p.tk.monotonic_now(), late);
}

// Independent review P0: signed subtraction before expiry check overflowed under UBSan for
// INT64_MIN deadlines (and other representational extremes) after mono_ns advanced.
TEST(timekeeper, ticks_for_handles_min_max_and_expired_deadlines_without_overflow)
{
    constexpr uint64_t hz = 1'000'000;
    fixture_parts p(hz, 32);
    ASSERT_EQ(p.tk.init(), errc::ok);
    p.counter.advance(1'000'000); // 1 s
    p.tk.update();
    const monotonic_time now = p.tk.monotonic_now();
    ASSERT_EQ(now.time_since_epoch(), 1s);

    const tick_deadline expired_min = p.tk.ticks_for(monotonic_time{nanoseconds{INT64_MIN}});
    EXPECT_FALSE(expired_min.clamped);
    EXPECT_EQ(expired_min.value.value, p.counter.total() & 0xFFFF'FFFFU);

    const tick_deadline expired_past = p.tk.ticks_for(now - 1ns);
    EXPECT_FALSE(expired_past.clamped);
    EXPECT_EQ(expired_past.value.value, expired_min.value.value);

    const tick_deadline at_now = p.tk.ticks_for(now);
    EXPECT_FALSE(at_now.clamped);
    EXPECT_EQ(at_now.value.value, expired_min.value.value);

    const tick_deadline soon = p.tk.ticks_for(now + 1ms);
    EXPECT_FALSE(soon.clamped);
    EXPECT_NE(soon.value.value, expired_min.value.value);

    const tick_deadline far = p.tk.ticks_for(monotonic_time{nanoseconds{INT64_MAX}});
    EXPECT_TRUE(far.clamped);
}

} // namespace
} // namespace chronos::timekeeping
