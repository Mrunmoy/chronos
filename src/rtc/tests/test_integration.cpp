// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Lifecycle steps 1-3 end to end with the real timekeeper: monotonic from boot, realtime from
// the RTC and persisted state, quality unsynchronised; then a synchronised period writes the
// RTC back and persists the state for the next boot.

#include "chronos/core/lock.hpp"
#include "chronos/rtc/boot.hpp"
#include "chronos/rtc/persistent_state.hpp"
#include "chronos/rtc/ram_storage.hpp"
#include "chronos/rtc/sync_adapter.hpp"
#include "chronos/rtc/writeback.hpp"
#include "chronos/test/manual_counter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"
#include "fake_rtc.hpp"

#include <gtest/gtest.h>

#include <array>

namespace chronos::rtc
{
namespace
{

using namespace std::chrono_literals;

static_assert(realtime_initialisable<timekeeping::timekeeper>);

TEST(rtc_integration, boot_sync_writeback_reboot)
{
    chronos::test::manual_counter counter{1'000'000};
    core::null_lock lock;
    timekeeping::timekeeper tk{counter, lock};
    ASSERT_EQ(tk.init(), errc::ok);
    counter.advance(2'000'000); // 2 s since power-on
    tk.update();

    test::fake_rtc rtc;
    rtc.device_info.resolution = 1s;
    rtc.device_info.drift_bound_ppb = 20'000;
    rtc.value.seconds = 1'800'000'000;

    std::array<std::byte, 256> nv{};
    ram_storage storage{nv};
    persistent_store store{storage};
    ASSERT_EQ(store.load().error(), errc::not_found);

    // Boot 1: never-set RTC -> realtime set, unsynchronised, unbounded error.
    const boot_estimate first = estimate_boot_time(rtc, tk, nullptr).value();
    ASSERT_EQ(apply_boot_estimate(tk, first), errc::ok);
    EXPECT_EQ(tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(tk.quality().trust, trust_level::untrusted);
    EXPECT_EQ(tk.quality().max_error, nanoseconds::max());
    EXPECT_EQ(tk.realtime_now().time_since_epoch(), 1'800'000'000s + 500ms);
    EXPECT_GE(tk.monotonic_now().time_since_epoch(), 2s); // monotonic untouched by the RTC

    // The unsynchronised realtime is never written back to the RTC.
    writeback_policy policy{writeback_config{}, rtc.info()};
    EXPECT_EQ(policy.evaluate(tk.monotonic_now(), tk.quality()),
              writeback_decision::not_synchronised);

    // A reference (stand-in for discipline) synchronises realtime 3.2 s later than the RTC said.
    ASSERT_EQ(tk.step_realtime(3'200ms), errc::ok);
    clock_quality q{};
    q.state = sync_state::synchronised;
    q.trust = trust_level::authenticated;
    q.max_error = 5ms;
    q.est_error = 1ms;
    tk.set_quality(q);
    ASSERT_EQ(policy.evaluate(tk.monotonic_now(), tk.quality()), writeback_decision::write);
    const write_plan plan =
        plan_write(tk.realtime_now(), tk.quality().max_error, rtc_format::seconds, rtc.info())
            .value();
    counter.advance(static_cast<uint64_t>((plan.at - tk.realtime_now()).count() /
                                          1000)); // wait for the boundary
    tk.update();
    ASSERT_EQ(tk.realtime_now(), plan.at);
    ASSERT_EQ(rtc.write(plan.value), errc::ok);
    policy.on_written(tk.monotonic_now(), plan.uncertainty);

    persistent_state state{};
    record_rtc_set(state, calendar::from_realtime(plan.at), plan.uncertainty);
    state.last_known_good_valid = true;
    state.last_known_good = calendar::from_realtime(tk.realtime_now());
    state.last_known_good_uncertainty = tk.quality().max_error;
    ASSERT_EQ(store.save(state), errc::ok);

    // Boot 2, one day later per the RTC: bounded error from the stored set time.
    rtc.value.seconds += 86'400;
    persistent_store reboot_store{storage};
    const persistent_state loaded = reboot_store.load().value();
    chronos::test::manual_counter counter2{1'000'000};
    timekeeping::timekeeper tk2{counter2, lock};
    ASSERT_EQ(tk2.init(), errc::ok);
    const boot_estimate second = estimate_boot_time(rtc, tk2, &loaded).value();
    ASSERT_EQ(apply_boot_estimate(tk2, second), errc::ok);
    EXPECT_EQ(tk2.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(tk2.quality().max_error, 500ms + 5ms + 1'728ms); // res/2 + set error + 20 ppm x 1 day
    EXPECT_EQ(tk2.realtime_now(), plan.at + 86'400s + 500ms);

#if __has_include("chronos/sync/observation.hpp")
    const sync::time_observation obs = to_observation(second, 7);
    EXPECT_EQ(obs.kind, sync::reference_kind::rtc);
    EXPECT_EQ(obs.trust, trust_level::untrusted);
    EXPECT_EQ(obs.stratum, 16);
    EXPECT_EQ(obs.uncertainty, second.uncertainty);
    EXPECT_EQ(obs.local, second.at);
#endif
}

} // namespace
} // namespace chronos::rtc
