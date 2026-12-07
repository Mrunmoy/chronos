// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Accelerated simulation (ctest label "stress"): 45 years of virtual time (1971-12-31 to
// 2017-01-02) on a 32-bit 32.768 kHz counter (wraps every 36 h, ~11 000 wraps) with a
// +15 ppm crystal corrected to within the frequency_offset resolution. The test plays the
// integrator: at each of the 27 positive leap seconds in the compiled-in IERS/IANA table it
// steps realtime back by one second at the UTC midnight (POSIX repeats 23:59:59) and records the
// new TAI - UTC, the way a kernel applies a leap second announced by a reference.
//
// Checked:
// * raw_monotonic and monotonic never decrease and are untouched by every leap;
// * TAI is continuous across each leap (the realtime step and the offset change cancel);
// * TAI - realtime always equals the calendar leap table's TAI - UTC for the current realtime;
// * a realtime-armed timer set for 00:00:10 after the leap is re-projected by the step and
//   expires 11 s of monotonic time after the first 00:00:00.

#include "stress_support.hpp"

#include "chronos/calendar/default_leap_table.hpp"
#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/sim_clocksource.hpp"
#include "chronos/sim/timekeeper_driver.hpp"
#include "chronos/timers/tickless.hpp"
#include "chronos/timers/timer_queue.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <string>

namespace chronos::stress
{
namespace
{

using namespace std::chrono_literals;
using sim::true_time;

constexpr int64_t k_ns = 1'000'000'000;
constexpr int64_t k_day = 86'400;
constexpr int64_t k_start_posix = 63'072'000 - k_day; // 1971-12-31T00:00:00Z
constexpr int64_t k_end_posix = 1'483'228'800 + k_day; // 2017-01-02T00:00:00Z

TEST(stress_leap_seconds, decades_of_positive_leaps_applied_by_stepping_realtime)
{
    const calendar::leap_table table = calendar::default_leap_table();
    const auto entries = table.entries();
    ASSERT_GE(entries.size(), 28U);

    sim::engine eng;
    sim::oscillator_config oc;
    oc.nominal_hz = 32'768;
    oc.offset_ppm = 15.0;
    oc.segment = 1h;
    sim::oscillator osc{oc};
    sim::sim_clocksource_config cc;
    cc.width_bits = 32;
    sim::sim_clocksource counter{eng, osc, cc};
    timekeeping::timekeeper_config tkc;
    tkc.max_update_interval = 2h;
    sim::timekeeper_driver drv{eng, counter, tkc};
    ASSERT_EQ(drv.start(1h), errc::ok);
    timekeeping::timekeeper& tk = drv.tk();
    ASSERT_EQ(tk.set_frequency(frequency_offset::from_ppb(-15'000)), errc::ok);
    ASSERT_EQ(tk.set_realtime(realtime_time{nanoseconds{k_start_posix * k_ns}}), errc::ok);
    ASSERT_EQ(tk.set_tai_offset(entries[0].tai_minus_utc), errc::ok);

    core::null_lock lock;
    timers::static_timer_queue<4> queue{lock};
    const timers::timer_handle alarm = queue.create({}).value();

    uint64_t monotonic_violations = 0;
    uint64_t table_mismatches = 0;
    uint64_t tai_discontinuities = 0;
    uint64_t misplaced_alarms = 0;
    uint64_t leaps = 0;
    int64_t worst_leap_timing_ns = 0;
    int64_t last_raw = INT64_MIN;
    int64_t last_mono = INT64_MIN;

    const auto check_monotonic = [&] {
        const int64_t raw = tk.raw_monotonic_now().time_since_epoch().count();
        const int64_t mono = tk.monotonic_now().time_since_epoch().count();
        monotonic_violations += (raw < last_raw || mono < last_mono) ? 1U : 0U;
        last_raw = raw;
        last_mono = mono;
    };

    // Hourly at hh:30 (realtime is within ~1 s of true time, so never near a midnight).
    eng.schedule_periodic(true_time{30min}, 1h, [&] {
        check_monotonic();
        const int64_t rt = tk.realtime_now().time_since_epoch().count();
        const int64_t tai = tk.tai_now().value().time_since_epoch().count();
        if (rt / k_ns < entries[0].effective)
        {
            return; // TAI - UTC is not an integer before 1972; the table does not answer
        }
        const auto expected = table.tai_minus_utc(calendar::posix_instant{rt / k_ns, 0});
        if (!expected.has_value() || tai - rt != int64_t{expected.value()} * k_ns)
        {
            ++table_mismatches;
        }
    }, 100);

    // Leap application. Two hours before each leap (by the corrected clock) re-aim at the exact
    // realtime midnight; there, step realtime back and record the new offset.
    const auto realtime_s = [&] { return tk.realtime_now().time_since_epoch().count(); };
    for (std::size_t i = 1; i < entries.size(); ++i)
    {
        const int64_t midnight = entries[i].effective;
        if (midnight >= k_end_posix)
        {
            break;
        }
        const int16_t new_offset = entries[i].tai_minus_utc;
        ASSERT_EQ(new_offset, entries[i - 1].tai_minus_utc + 1); // positive leaps only so far
        eng.schedule_at(true_time{nanoseconds{(midnight - 7200 - k_start_posix) * k_ns}}, [&, midnight,
                                                                                          new_offset] {
            const int64_t remaining = midnight * k_ns - realtime_s();
            eng.schedule_after(nanoseconds{remaining}, [&, midnight, new_offset] {
                check_monotonic();
                const int64_t timing = realtime_s() - midnight * k_ns;
                worst_leap_timing_ns = std::max(worst_leap_timing_ns, std::abs(timing));
                // Alarm at 00:00:10 realtime, armed before the leap is applied.
                ASSERT_EQ(queue.arm_at_realtime(alarm, realtime_time{nanoseconds{(midnight + 10) * k_ns}}),
                          errc::ok);
                ASSERT_EQ(timers::sync_realtime(queue, tk), errc::ok);
                const int64_t mono0 = tk.monotonic_now().time_since_epoch().count();
                const int64_t tai0 = tk.tai_now().value().time_since_epoch().count();
                const uint32_t gen0 = tk.realtime_generation();

                ASSERT_EQ(tk.step_realtime(-1s), errc::ok);
                ASSERT_EQ(tk.set_tai_offset(new_offset), errc::ok);
                ++leaps;

                check_monotonic();
                const int64_t tai1 = tk.tai_now().value().time_since_epoch().count();
                tai_discontinuities += (tai1 != tai0) ? 1U : 0U;
                EXPECT_EQ(tk.realtime_generation(), gen0 + 1U);
                ASSERT_EQ(timers::sync_realtime(queue, tk), errc::ok);
                const int64_t due = queue.next_deadline().value().time_since_epoch().count();
                const int64_t expected_due = mono0 + 11 * k_ns - (realtime_s() + k_ns - midnight * k_ns);
                misplaced_alarms += std::abs(due - expected_due) > 1 ? 1U : 0U;
                (void)queue.cancel(alarm);
            }, 50);
        });
    }

    eng.run_until(true_time{nanoseconds{(k_end_posix - k_start_posix) * k_ns}});
    check_monotonic();

    RecordProperty("leaps", std::to_string(leaps));
    RecordProperty("worst_leap_timing_ns", std::to_string(worst_leap_timing_ns));
    RecordProperty("final_realtime_error_ns",
                   std::to_string(realtime_s() - (k_end_posix * k_ns - 27 * k_ns)));
    EXPECT_EQ(leaps, 27U);
    EXPECT_EQ(monotonic_violations, 0U);
    EXPECT_EQ(table_mismatches, 0U);
    EXPECT_EQ(tai_discontinuities, 0U);
    EXPECT_EQ(misplaced_alarms, 0U);
    EXPECT_LT(worst_leap_timing_ns, 1'000'000);
    EXPECT_EQ(tk.stats().late_updates, 0U);
    EXPECT_EQ(tk.tai_now().value().time_since_epoch().count() - realtime_s(), 37 * k_ns);
}

} // namespace
} // namespace chronos::stress
