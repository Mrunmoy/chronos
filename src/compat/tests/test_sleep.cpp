// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/clock_api.hpp"
#include "chronos/compat/posix_clock.h"

#include "fakes.hpp"

#include <gtest/gtest.h>

#include <cerrno>

namespace chronos::compat
{
namespace
{

constexpr int64_t k_s = 1'000'000'000;

TEST(posix_sleep, without_wait_environment_every_sleep_fails_with_enosys)
{
    test::fake_provider p;
    test::registration_guard g(&p, nullptr, nullptr);
    const timespec req{0, 1'000};
    timespec rem{9, 9};
    EXPECT_EQ(chronos_nanosleep(&req, &rem), ENOSYS);
    EXPECT_EQ(rem.tv_sec, 9); // untouched
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem), ENOSYS);
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_REALTIME, CHRONOS_TIMER_ABSTIME, &req, nullptr),
              ENOSYS);
    EXPECT_EQ(sleep_for(nanoseconds{1}, nullptr), errc::unavailable);
}

TEST(posix_sleep, without_provider_sleep_fails_with_enosys)
{
    test::fake_provider p;
    test::fake_wait w(p);
    test::registration_guard g(nullptr, nullptr, &w);
    const timespec req{0, 1'000};
    EXPECT_EQ(chronos_nanosleep(&req, nullptr), ENOSYS);
    EXPECT_EQ(w.waits, 0);
}

TEST(posix_sleep, nanosleep_waits_until_the_monotonic_deadline)
{
    test::fake_provider p;
    p.set(clock_id::monotonic, 10 * k_s);
    test::fake_wait w(p);
    test::registration_guard g(&p, nullptr, &w);

    const timespec req{1, 500'000'000};
    ASSERT_EQ(chronos_nanosleep(&req, nullptr), 0);
    EXPECT_EQ(w.waits, 1);
    EXPECT_EQ(w.last_deadline.time_since_epoch().count(), 11 * k_s + 500'000'000);
    EXPECT_EQ(p.now(clock_id::monotonic).value().count(), 11 * k_s + 500'000'000);
}

TEST(posix_sleep, zero_sleep_returns_without_waiting)
{
    test::fake_provider p;
    test::fake_wait w(p);
    test::registration_guard g(&p, nullptr, &w);
    const timespec req{0, 0};
    EXPECT_EQ(chronos_nanosleep(&req, nullptr), 0);
    EXPECT_EQ(w.waits, 0);
}

TEST(posix_sleep, early_wake_reported_ok_is_rechecked_and_waited_again)
{
    test::fake_provider p;
    test::fake_wait w(p);
    w.short_ns = k_s / 2;
    test::registration_guard g(&p, nullptr, &w);
    const timespec req{1, 0};
    ASSERT_EQ(chronos_nanosleep(&req, nullptr), 0);
    EXPECT_EQ(w.waits, 2);
    EXPECT_EQ(p.now(clock_id::monotonic).value().count(), k_s);
}

TEST(posix_sleep, cancelled_wait_reports_eintr_with_remaining_time)
{
    test::fake_provider p;
    test::fake_wait w(p);
    w.before_wake = [&](int) {
        p.advance(k_s / 2);
        return errc::cancelled;
    };
    test::registration_guard g(&p, nullptr, &w);
    const timespec req{1, 0};
    timespec rem{};
    EXPECT_EQ(chronos_nanosleep(&req, &rem), EINTR);
    EXPECT_EQ(rem.tv_sec, 0);
    EXPECT_EQ(rem.tv_nsec, 500'000'000);
}

TEST(posix_sleep, interrupted_clock_nanosleep_reports_remaining_time)
{
    test::fake_provider p;
    test::fake_wait w(p);
    w.before_wake = [&](int) {
        p.advance(k_s / 4);
        return errc::cancelled;
    };
    test::registration_guard g(&p, nullptr, &w);
    const timespec req{2, 0};
    timespec rem{};
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem), EINTR);
    EXPECT_EQ(rem.tv_sec, 1);
    EXPECT_EQ(rem.tv_nsec, 750'000'000);
}

TEST(posix_sleep, absolute_realtime_sleep_rechecks_after_a_backward_step)
{
    test::fake_provider p;
    p.set(clock_id::realtime, 1'000 * k_s);
    p.set(clock_id::monotonic, 5 * k_s);
    test::fake_wait w(p);
    // During the first wait realtime is stepped back by 10 s: the sleep must continue.
    w.before_wake = [&](int n) {
        if (n == 1)
        {
            p.set(clock_id::realtime, p.now(clock_id::realtime).value().count() - 10 * k_s);
        }
        return errc::ok;
    };
    test::registration_guard g(&p, nullptr, &w);

    const timespec deadline{1'002, 0};
    ASSERT_EQ(chronos_clock_nanosleep(CLOCK_REALTIME, CHRONOS_TIMER_ABSTIME, &deadline, nullptr),
              0);
    EXPECT_EQ(w.waits, 2);
    EXPECT_GE(p.now(clock_id::realtime).value().count(), 1'002 * k_s);
    // First wait targeted monotonic 7 s, second the 10 s lost to the step.
    EXPECT_EQ(p.now(clock_id::monotonic).value().count(), 17 * k_s);
}

TEST(posix_sleep, absolute_sleep_in_the_past_returns_immediately)
{
    test::fake_provider p;
    p.set(clock_id::monotonic, 5 * k_s);
    test::fake_wait w(p);
    test::registration_guard g(&p, nullptr, &w);
    const timespec past{4, 0};
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_MONOTONIC, CHRONOS_TIMER_ABSTIME, &past, nullptr), 0);
    EXPECT_EQ(w.waits, 0);
}

TEST(posix_sleep, endless_backward_steps_are_bounded)
{
    test::fake_provider p;
    test::fake_wait w(p);
    w.before_wake = [&](int) {
        p.set(clock_id::realtime, -10 * k_s); // stepped back on every wake
        return errc::ok;
    };
    test::registration_guard g(&p, nullptr, &w);
    const timespec deadline{1, 0};
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_REALTIME, CHRONOS_TIMER_ABSTIME, &deadline, nullptr),
              EINTR);
    EXPECT_EQ(w.waits, static_cast<int>(k_max_wait_rounds));
}

TEST(posix_sleep, environment_that_cannot_block_is_reported)
{
    test::fake_provider p;
    test::fake_wait w(p);
    w.before_wake = [](int) { return errc::not_supported; };
    test::registration_guard g(&p, nullptr, &w);
    const timespec req{0, 10};
    EXPECT_EQ(chronos_nanosleep(&req, nullptr), EINVAL);
}

TEST(posix_sleep, malformed_requests_are_rejected)
{
    test::fake_provider p;
    test::fake_wait w(p);
    test::registration_guard g(&p, nullptr, &w);
    const timespec bad{0, 1'000'000'000};
    const timespec negative{-1, 0};
    EXPECT_EQ(chronos_nanosleep(nullptr, nullptr), EINVAL);
    EXPECT_EQ(chronos_nanosleep(&bad, nullptr), EINVAL);
    EXPECT_EQ(chronos_nanosleep(&negative, nullptr), EINVAL);
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_MONOTONIC, 0, &negative, nullptr), EINVAL);
    EXPECT_EQ(chronos_clock_nanosleep(CLOCK_PROCESS_CPUTIME_ID, 0, &bad, nullptr), EINVAL);
    EXPECT_EQ(w.waits, 0);
}

} // namespace
} // namespace chronos::compat
