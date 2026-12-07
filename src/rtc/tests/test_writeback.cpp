// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/rtc/writeback.hpp"

#include <gtest/gtest.h>

namespace chronos::rtc
{
namespace
{

using namespace std::chrono_literals;

clock_quality synced(nanoseconds max_error = 1ms, trust_level trust = trust_level::unauthenticated)
{
    clock_quality q{};
    q.state = sync_state::synchronised;
    q.trust = trust;
    q.max_error = max_error;
    q.est_error = max_error;
    return q;
}

rtc_info crystal()
{
    rtc_info i{};
    i.resolution = 1s;
    i.drift_bound_ppb = 20'000;
    i.min_year = 2000;
    i.max_year = 2099;
    return i;
}

TEST(writeback, never_writes_unsynchronised_or_untrusted_time)
{
    writeback_config cfg{};
    cfg.min_trust = trust_level::authenticated;
    const writeback_policy p{cfg, crystal()};
    const monotonic_time now{1h};
    clock_quality q = synced();
    q.state = sync_state::unsynchronised;
    EXPECT_EQ(p.evaluate(now, q), writeback_decision::not_synchronised);
    q.state = sync_state::holdover;
    EXPECT_EQ(p.evaluate(now, q), writeback_decision::not_synchronised);
    q.state = sync_state::acquiring;
    EXPECT_EQ(p.evaluate(now, q), writeback_decision::not_synchronised);
    EXPECT_EQ(p.evaluate(now, synced(1ms, trust_level::unauthenticated)),
              writeback_decision::untrusted);
    EXPECT_EQ(p.evaluate(now, synced(1s, trust_level::authenticated)),
              writeback_decision::inaccurate);
    EXPECT_EQ(p.evaluate(now, synced(1ms, trust_level::authenticated)), writeback_decision::write);
}

TEST(writeback, holdover_only_when_allowed)
{
    writeback_config cfg{};
    cfg.allow_holdover = true;
    const writeback_policy p{cfg, crystal()};
    clock_quality q = synced();
    q.state = sync_state::holdover;
    EXPECT_EQ(p.evaluate(monotonic_time{1h}, q), writeback_decision::write);
}

TEST(writeback, interval_and_predicted_error_schedule)
{
    writeback_config cfg{};
    cfg.min_interval = 1h;
    cfg.max_interval = 24h;
    cfg.max_rtc_error = 500ms;
    writeback_policy p{cfg, crystal()};
    EXPECT_EQ(p.predicted_rtc_error(monotonic_time{0s}), nanoseconds::max());
    p.on_written(monotonic_time{0s}, 10ms);
    EXPECT_EQ(p.evaluate(monotonic_time{30min}, synced()), writeback_decision::too_soon);
    EXPECT_EQ(p.evaluate(monotonic_time{2h}, synced()), writeback_decision::not_due);
    // 20 ppm x 6.5 h = 468 ms + 10 ms < 500 ms; 20 ppm x 7 h = 504 ms > 500 ms.
    EXPECT_EQ(p.predicted_rtc_error(monotonic_time{6h + 30min}), 468ms + 10ms);
    EXPECT_EQ(p.evaluate(monotonic_time{6h + 30min}, synced()), writeback_decision::not_due);
    EXPECT_EQ(p.evaluate(monotonic_time{7h}, synced()), writeback_decision::write);
    // A precise RTC is still refreshed at max_interval.
    rtc_info tcxo = crystal();
    tcxo.drift_bound_ppb = 100;
    writeback_policy q{cfg, tcxo};
    q.on_written(monotonic_time{0s}, 0ns);
    EXPECT_EQ(q.evaluate(monotonic_time{23h}, synced()), writeback_decision::not_due);
    EXPECT_EQ(q.evaluate(monotonic_time{24h}, synced()), writeback_decision::write);
    EXPECT_EQ(q.evaluate(monotonic_time{0s} - 1s, synced()), writeback_decision::too_soon);
}

TEST(writeback, plan_aligns_to_the_next_second)
{
    const realtime_time now{1'800'000'000s + 250ms};
    const write_plan w = plan_write(now, 2ms, rtc_format::broken_down, crystal()).value();
    EXPECT_EQ(w.at, realtime_time{1'800'000'001s});
    EXPECT_EQ(w.value.format, rtc_format::broken_down);
    EXPECT_EQ(w.value.civil, (calendar::civil_time{2027, 1, 15, 8, 0, 1, 0}));
    EXPECT_EQ(w.uncertainty, 2ms);
    const write_plan exact =
        plan_write(realtime_time{1'800'000'000s}, 0ns, rtc_format::seconds, crystal()).value();
    EXPECT_EQ(exact.at, realtime_time{1'800'000'000s});
    EXPECT_EQ(exact.value.seconds, 1'800'000'000);
    rtc_info fine = crystal();
    fine.resolution = 1ms;
    const write_plan sub = plan_write(now, 0ns, rtc_format::seconds, fine).value();
    EXPECT_EQ(sub.at, now);
    EXPECT_EQ(sub.value.nanoseconds, 250'000'000U);
    // A 2000..2099 device cannot hold 2100.
    EXPECT_EQ(
        plan_write(realtime_time{4'102'444'800s}, 0ns, rtc_format::broken_down, crystal()).error(),
        errc::out_of_range);
    EXPECT_EQ(plan_write(now, -1ns, rtc_format::seconds, crystal()).error(),
              errc::invalid_argument);
}

TEST(writeback, record_rtc_set_updates_state)
{
    persistent_state s{};
    record_rtc_set(s, calendar::posix_instant{5, 0}, 3ms);
    EXPECT_TRUE(s.rtc_set_valid);
    EXPECT_EQ(s.rtc_last_set.seconds, 5);
    EXPECT_EQ(s.rtc_set_uncertainty, 3ms);
}

TEST(writeback, rtc_frequency_estimate)
{
    // Over one day the RTC gained 1.728 s: +20 ppm.
    const rtc_comparison a{calendar::posix_instant{1'000'000, 0}, realtime_time{1'000'000s}, 1ms};
    const rtc_comparison b{calendar::posix_instant{1'086'401, 728'000'000},
                           realtime_time{1'086'400s}, 1ms};
    const rtc_frequency_estimate e = estimate_rtc_frequency(a, b, 1s).value();
    EXPECT_EQ(e.frequency, frequency_offset::from_ppb(20'000));
    // (1 s + 2 ms) / 86400 s = 11.597 ppm.
    EXPECT_EQ(e.uncertainty.ppb(), 11'597);
    const rtc_comparison slow{calendar::posix_instant{1'086'398, 272'000'000},
                              realtime_time{1'086'400s}, 1ms};
    EXPECT_EQ(estimate_rtc_frequency(a, slow, 1s).value().frequency,
              frequency_offset::from_ppb(-20'000));
    EXPECT_EQ(estimate_rtc_frequency(b, a, 1s).error(), errc::invalid_argument);
    const rtc_comparison broken{calendar::posix_instant{1'186'400, 0}, realtime_time{1'086'400s},
                                1ms};
    EXPECT_EQ(estimate_rtc_frequency(a, broken, 1s).error(), errc::out_of_range);
}

} // namespace
} // namespace chronos::rtc
