// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/clock_api.hpp"
#include "chronos/compat/posix_clock.h"
#include "chronos/compat/timekeeper_clock.hpp"
#include "chronos/core/detail/civil.hpp"
#include "chronos/test/manual_counter.hpp"
#include "fakes.hpp"

#include <gtest/gtest.h>
#include <sys/time.h>

#include <cerrno>
#include <limits>

namespace chronos::compat
{
namespace
{

constexpr int64_t k_s = 1'000'000'000;

TEST(posix_clock_ids, map_platform_ids_onto_chronos_domains)
{
    EXPECT_EQ(from_posix_clock(CLOCK_REALTIME).value(), clock_id::realtime);
    EXPECT_EQ(from_posix_clock(CLOCK_MONOTONIC).value(), clock_id::monotonic);
    EXPECT_EQ(from_posix_clock(CLOCK_MONOTONIC_RAW).value(), clock_id::raw_monotonic);
    EXPECT_EQ(from_posix_clock(CLOCK_BOOTTIME).value(), clock_id::boottime);
    EXPECT_EQ(from_posix_clock(CLOCK_TAI).value(), clock_id::tai);
    EXPECT_EQ(from_posix_clock(CLOCK_PROCESS_CPUTIME_ID).error(), errc::invalid_argument);
    EXPECT_EQ(from_posix_clock(CLOCK_THREAD_CPUTIME_ID).error(), errc::invalid_argument);
    // On a hosted platform the Chronos constants are the platform's own.
    EXPECT_EQ(CHRONOS_CLOCK_MONOTONIC, CLOCK_MONOTONIC);
    EXPECT_EQ(CHRONOS_CLOCK_TAI, CLOCK_TAI);
}

TEST(posix_clock, nothing_registered_fails_with_enosys_and_never_uses_host_time)
{
    ASSERT_EQ(registered_clock_provider(), nullptr);
    timespec ts{123, 456};
    EXPECT_EQ(chronos_clock_gettime(CLOCK_REALTIME, &ts), ENOSYS);
    EXPECT_EQ(chronos_clock_gettime(CLOCK_MONOTONIC, &ts), ENOSYS);
    EXPECT_EQ(ts.tv_sec, 123);
    EXPECT_EQ(ts.tv_nsec, 456);
    EXPECT_EQ(chronos_clock_getres(CLOCK_MONOTONIC, &ts), ENOSYS);
    timeval tv{};
    EXPECT_EQ(chronos_gettimeofday(&tv), ENOSYS);
    time_t t = 7;
    EXPECT_EQ(chronos_time(&t), ENOSYS);
    EXPECT_EQ(t, 7);
    EXPECT_EQ(now(clock_id::realtime).error(), errc::unavailable);
}

TEST(posix_clock, gettime_reads_each_domain_from_the_provider)
{
    test::fake_provider p;
    p.set(clock_id::realtime, 1'893'456'000 * k_s + 123'456'789);
    p.set(clock_id::monotonic, 42 * k_s + 1);
    p.set(clock_id::raw_monotonic, 41 * k_s + 999'999'999);
    p.set(clock_id::boottime, 50 * k_s);
    p.set(clock_id::tai, 1'893'456'037 * k_s);
    test::registration_guard g(&p, nullptr, nullptr);

    timespec ts{};
    ASSERT_EQ(chronos_clock_gettime(CLOCK_REALTIME, &ts), 0);
    EXPECT_EQ(ts.tv_sec, 1'893'456'000);
    EXPECT_EQ(ts.tv_nsec, 123'456'789);
    ASSERT_EQ(chronos_clock_gettime(CLOCK_MONOTONIC, &ts), 0);
    EXPECT_EQ(ts.tv_sec, 42);
    EXPECT_EQ(ts.tv_nsec, 1);
    ASSERT_EQ(chronos_clock_gettime(CLOCK_MONOTONIC_RAW, &ts), 0);
    EXPECT_EQ(ts.tv_sec, 41);
    EXPECT_EQ(ts.tv_nsec, 999'999'999);
    ASSERT_EQ(chronos_clock_gettime(CLOCK_BOOTTIME, &ts), 0);
    EXPECT_EQ(ts.tv_sec, 50);
    ASSERT_EQ(chronos_clock_gettime(CLOCK_TAI, &ts), 0);
    EXPECT_EQ(ts.tv_sec, 1'893'456'037);

    EXPECT_EQ(chronos_clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts), EINVAL);
    EXPECT_EQ(chronos_clock_gettime(CLOCK_REALTIME, nullptr), EINVAL);
}

TEST(posix_clock, values_before_the_epoch_are_floored)
{
    test::fake_provider p;
    p.set(clock_id::realtime, -1);
    test::registration_guard g(&p, nullptr, nullptr);

    timespec ts{};
    ASSERT_EQ(chronos_clock_gettime(CLOCK_REALTIME, &ts), 0);
    EXPECT_EQ(ts.tv_sec, -1);
    EXPECT_EQ(ts.tv_nsec, 999'999'999);
    timeval tv{};
    ASSERT_EQ(chronos_gettimeofday(&tv), 0);
    EXPECT_EQ(tv.tv_sec, -1);
    EXPECT_EQ(tv.tv_usec, 999'999);
    time_t t = 0;
    ASSERT_EQ(chronos_time(&t), 0);
    EXPECT_EQ(t, -1);
}

// Far-negative nanosecond counts must still floor into a non-negative sub-second field
// without reconstructing the remainder by multiplication (INT64_MIN hazard).
TEST(posix_clock, extreme_negative_nanoseconds_floor_without_overflow)
{
    constexpr int64_t k_value = std::numeric_limits<int64_t>::min() + 5;
    test::fake_provider p;
    p.set(clock_id::realtime, k_value);
    test::registration_guard g(&p, nullptr, nullptr);

    timespec ts{};
    ASSERT_EQ(chronos_clock_gettime(CLOCK_REALTIME, &ts), 0);
    EXPECT_EQ(ts.tv_sec, core::detail::floor_div(k_value, k_s));
    EXPECT_EQ(ts.tv_nsec, core::detail::floor_mod(k_value, k_s));

    timeval tv{};
    ASSERT_EQ(chronos_gettimeofday(&tv), 0);
    const int64_t us = core::detail::floor_div(k_value, 1'000);
    EXPECT_EQ(tv.tv_sec, core::detail::floor_div(us, 1'000'000));
    EXPECT_EQ(tv.tv_usec, core::detail::floor_mod(us, 1'000'000));
}

TEST(posix_clock, gettimeofday_and_time_truncate_realtime)
{
    test::fake_provider p;
    p.set(clock_id::realtime, 1'000 * k_s + 999'999'999);
    test::registration_guard g(&p, nullptr, nullptr);

    timeval tv{};
    ASSERT_EQ(chronos_gettimeofday(&tv), 0);
    EXPECT_EQ(tv.tv_sec, 1'000);
    EXPECT_EQ(tv.tv_usec, 999'999);
    time_t t = 0;
    ASSERT_EQ(chronos_time(&t), 0);
    EXPECT_EQ(t, 1'000);
    EXPECT_EQ(chronos_gettimeofday(nullptr), EINVAL);
    EXPECT_EQ(chronos_time(nullptr), EINVAL);
}

TEST(posix_clock, unsynchronised_tai_reports_eagain)
{
    test::fake_provider p;
    p.fail(clock_id::tai, errc::unsynchronised);
    test::registration_guard g(&p, nullptr, nullptr);
    timespec ts{};
    EXPECT_EQ(chronos_clock_gettime(CLOCK_TAI, &ts), EAGAIN);
    p.fail(clock_id::tai, errc::not_supported);
    EXPECT_EQ(chronos_clock_gettime(CLOCK_TAI, &ts), EINVAL);
}

TEST(posix_clock, getres_reports_provider_resolution_and_accepts_null)
{
    test::fake_provider p;
    p.m_resolution = 40;
    test::registration_guard g(&p, nullptr, nullptr);
    timespec ts{};
    ASSERT_EQ(chronos_clock_getres(CLOCK_MONOTONIC, &ts), 0);
    EXPECT_EQ(ts.tv_sec, 0);
    EXPECT_EQ(ts.tv_nsec, 40);
    EXPECT_EQ(chronos_clock_getres(CLOCK_REALTIME, nullptr), 0);
    EXPECT_EQ(chronos_clock_getres(CLOCK_PROCESS_CPUTIME_ID, &ts), EINVAL);
}

TEST(posix_clock, settime_is_gated_by_a_registered_writer)
{
    test::fake_provider p;
    test::registration_guard g(&p, nullptr, nullptr);
    const timespec ts{1'893'456'000, 5};
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &ts), EPERM);

    test::fake_writer w;
    ASSERT_EQ(register_clock_writer(w), errc::ok);
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &ts), 0);
    EXPECT_EQ(w.last_id, clock_id::realtime);
    EXPECT_EQ(w.last_value.count(), 1'893'456'000 * k_s + 5);

    w.outcome = errc::rejected;
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &ts), EPERM);
    w.outcome = errc::not_supported;
    EXPECT_EQ(chronos_clock_settime(CLOCK_TAI, &ts), EINVAL);
    ASSERT_EQ(unregister_clock_writer(w), errc::ok);
}

TEST(posix_clock, settime_rejects_monotonic_clocks_and_malformed_values)
{
    test::fake_writer w;
    test::registration_guard g(nullptr, &w, nullptr);
    const timespec ok{10, 0};
    EXPECT_EQ(chronos_clock_settime(CLOCK_MONOTONIC, &ok), EINVAL);
    EXPECT_EQ(chronos_clock_settime(CLOCK_MONOTONIC_RAW, &ok), EINVAL);
    EXPECT_EQ(chronos_clock_settime(CLOCK_BOOTTIME, &ok), EINVAL);
    EXPECT_EQ(chronos_clock_settime(CLOCK_PROCESS_CPUTIME_ID, &ok), EINVAL);
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, nullptr), EINVAL);
    const timespec bad_nsec{10, 1'000'000'000};
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &bad_nsec), EINVAL);
    const timespec neg_nsec{10, -1};
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &neg_nsec), EINVAL);
    const timespec negative{-1, 0};
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &negative), EINVAL);
    const timespec huge{INT64_MAX / 1'000'000'000 + 1, 0};
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &huge), EINVAL);
    EXPECT_EQ(w.calls, 0);
}

// End to end through the real timekeeper: realtime set via clock_settime is what
// clock_gettime, gettimeofday and time report; monotonic is unaffected by the step.
TEST(timekeeper_clock, serves_posix_calls_from_a_real_timekeeper)
{
    chronos::test::manual_counter counter(25'000'000, 32);
    core::null_lock lock;
    timekeeping::timekeeper tk(counter, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    timekeeper_clock clock(tk);
    test::registration_guard g(&clock, &clock, nullptr);

    counter.advance(25'000'000); // 1 s
    tk.update();
    timespec mono{};
    ASSERT_EQ(chronos_clock_gettime(CLOCK_MONOTONIC, &mono), 0);
    EXPECT_EQ(mono.tv_sec, 1);
    EXPECT_EQ(mono.tv_nsec, 0);

    const timespec epoch_2030{1'893'456'000, 0};
    ASSERT_EQ(chronos_clock_settime(CLOCK_REALTIME, &epoch_2030), 0);
    counter.advance(12'500'000); // 0.5 s
    timespec rt{};
    ASSERT_EQ(chronos_clock_gettime(CLOCK_REALTIME, &rt), 0);
    EXPECT_EQ(rt.tv_sec, 1'893'456'000);
    EXPECT_EQ(rt.tv_nsec, 500'000'000);
    time_t t = 0;
    ASSERT_EQ(chronos_time(&t), 0);
    EXPECT_EQ(t, 1'893'456'000);
    ASSERT_EQ(chronos_clock_gettime(CLOCK_MONOTONIC, &mono), 0);
    EXPECT_EQ(mono.tv_sec, 1);
    EXPECT_EQ(mono.tv_nsec, 500'000'000);

    timespec res{};
    ASSERT_EQ(chronos_clock_getres(CLOCK_MONOTONIC, &res), 0);
    EXPECT_EQ(res.tv_nsec, 40); // 25 MHz

    timespec tai{};
    EXPECT_EQ(chronos_clock_gettime(CLOCK_TAI, &tai), EAGAIN);
    ASSERT_EQ(tk.set_tai_offset(37), errc::ok);
    ASSERT_EQ(chronos_clock_gettime(CLOCK_TAI, &tai), 0);
    EXPECT_EQ(tai.tv_sec, 1'893'456'037);
    EXPECT_EQ(chronos_clock_settime(CLOCK_TAI, &epoch_2030), EINVAL);
}

TEST(timekeeper_clock, settime_honours_the_timekeeper_step_policy)
{
    chronos::test::manual_counter counter(1'000'000, 64);
    core::null_lock lock;
    timekeeping::timekeeper tk(counter, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    tk.set_step_policy(timekeeping::step_policy{false, nanoseconds::max()});
    timekeeper_clock clock(tk);
    test::registration_guard g(&clock, &clock, nullptr);

    const timespec later{2'000, 0};
    const timespec earlier{1'000, 0};
    ASSERT_EQ(chronos_clock_settime(CLOCK_REALTIME, &later), 0); // first set always allowed
    EXPECT_EQ(chronos_clock_settime(CLOCK_REALTIME, &earlier), EPERM);
    timespec rt{};
    ASSERT_EQ(chronos_clock_gettime(CLOCK_REALTIME, &rt), 0);
    EXPECT_EQ(rt.tv_sec, 2'000);
}

} // namespace
} // namespace chronos::compat
