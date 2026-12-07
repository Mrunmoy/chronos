// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/posix_timer.h"

#include "chronos/compat/posix_timer_pool.hpp"
#include "chronos/core/lock.hpp"

#include "fakes.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <climits>
#include <cstdint>
#include <functional>
#include <vector>

namespace chronos::compat
{
namespace
{

constexpr int64_t k_ms = 1'000'000;
constexpr int64_t k_s = 1'000'000'000;

timespec ts(int64_t ns)
{
    timespec t{};
    t.tv_sec = static_cast<time_t>(ns / k_s);
    t.tv_nsec = static_cast<long>(ns % k_s);
    return t;
}

int64_t ns_of(const timespec& t)
{
    return static_cast<int64_t>(t.tv_sec) * k_s + t.tv_nsec;
}

chronos_itimerspec spec(int64_t value_ns, int64_t interval_ns = 0)
{
    chronos_itimerspec s{};
    s.it_value = ts(value_ns);
    s.it_interval = ts(interval_ns);
    return s;
}

struct notify_log
{
    std::vector<void*> values;
    std::function<void(void*)> hook;
};

notify_log* g_log = nullptr;

void record_notify(void* value)
{
    g_log->values.push_back(value);
    if (g_log->hook)
    {
        g_log->hook(value);
    }
}

/// Pool + provider registered for one test; dispatch() runs the queue at the provider's
/// monotonic time, as an integrator's timer task would.
class posix_timer_test : public ::testing::Test
{
protected:
    posix_timer_test()
        : m_guard(&provider, nullptr, nullptr)
    {
        provider.set(clock_id::monotonic, 1'000 * k_s);
        provider.set(clock_id::realtime, 1'700'000'000 * k_s);
        sync_realtime();
        EXPECT_EQ(register_posix_timer_pool(pool), errc::ok);
        g_log = &log;
    }

    ~posix_timer_test() override
    {
        EXPECT_EQ(unregister_posix_timer_pool(pool), errc::ok);
        g_log = nullptr;
    }

    [[nodiscard]] int64_t mono() const
    {
        return provider.now(clock_id::monotonic).value().count();
    }

    void sync_realtime()
    {
        const int64_t offs = provider.now(clock_id::realtime).value().count() - mono();
        (void)pool.queue().set_realtime_offset(nanoseconds{offs}, ++m_generation);
    }

    void advance(int64_t ns)
    {
        provider.advance(ns);
    }

    timers::dispatch_result dispatch()
    {
        return pool.queue().process_expired(monotonic_time{nanoseconds{mono()}}, 64);
    }

    chronos_timer_t make(clockid_t clock = CLOCK_MONOTONIC, void* value = nullptr)
    {
        chronos_sigevent sev{CHRONOS_SIGEV_CALLBACK, &record_notify, value};
        chronos_timer_t id = 0;
        EXPECT_EQ(chronos_timer_create(clock, &sev, &id), 0);
        return id;
    }

    test::fake_provider provider;
    core::null_lock lock;
    static_posix_timer_pool<4> pool{lock};
    notify_log log;

private:
    test::registration_guard m_guard;
    uint32_t m_generation{0};
};

// ── creation ────────────────────────────────────────────────────

TEST(posix_timer_unregistered, every_call_fails_with_enosys)
{
    ASSERT_EQ(registered_posix_timer_pool(), nullptr);
    chronos_sigevent sev{CHRONOS_SIGEV_NONE, nullptr, nullptr};
    chronos_timer_t id = 0;
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &sev, &id), ENOSYS);
    const chronos_itimerspec v = spec(k_s);
    chronos_itimerspec out{};
    int overrun = 0;
    EXPECT_EQ(chronos_timer_settime(1, 0, &v, nullptr), ENOSYS);
    EXPECT_EQ(chronos_timer_gettime(1, &out), ENOSYS);
    EXPECT_EQ(chronos_timer_getoverrun(1, &overrun), ENOSYS);
    EXPECT_EQ(chronos_timer_delete(1), ENOSYS);
}

TEST_F(posix_timer_test, create_rejects_unsupported_requests_with_einval)
{
    chronos_sigevent none{CHRONOS_SIGEV_NONE, nullptr, nullptr};
    chronos_sigevent cb_without_fn{CHRONOS_SIGEV_CALLBACK, nullptr, nullptr};
    chronos_sigevent signal_like{0, nullptr, nullptr};
    chronos_timer_t id = 0;
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, nullptr, &id), EINVAL); // POSIX: SIGALRM
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &signal_like, &id), EINVAL);
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &cb_without_fn, &id), EINVAL);
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &none, nullptr), EINVAL);
    EXPECT_EQ(chronos_timer_create(CLOCK_TAI, &none, &id), EINVAL);
    EXPECT_EQ(chronos_timer_create(CLOCK_BOOTTIME, &none, &id), EINVAL);
    EXPECT_EQ(chronos_timer_create(CLOCK_PROCESS_CPUTIME_ID, &none, &id), EINVAL);
    EXPECT_EQ(chronos_timer_create(CLOCK_REALTIME, &none, &id), 0);
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &none, &id), 0);
}

TEST_F(posix_timer_test, pool_exhaustion_is_eagain_and_delete_frees_a_slot)
{
    chronos_timer_t ids[4]{};
    for (auto& id : ids)
    {
        id = make();
    }
    chronos_sigevent none{CHRONOS_SIGEV_NONE, nullptr, nullptr};
    chronos_timer_t extra = 0;
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &none, &extra), EAGAIN);
    EXPECT_EQ(chronos_timer_delete(ids[2]), 0);
    EXPECT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &none, &extra), 0);
    EXPECT_NE(extra, ids[2]); // same slot, new generation
}

TEST_F(posix_timer_test, deleted_and_unknown_ids_are_einval)
{
    const chronos_timer_t id = make();
    ASSERT_EQ(chronos_timer_delete(id), 0);
    const chronos_itimerspec v = spec(k_s);
    chronos_itimerspec out{};
    int overrun = 0;
    for (const chronos_timer_t bad : {id, chronos_timer_t{0}, chronos_timer_t{0xFFFF'FFFFU},
                                      chronos_timer_t{(1U << 8) | 7U}})
    {
        EXPECT_EQ(chronos_timer_settime(bad, 0, &v, nullptr), EINVAL);
        EXPECT_EQ(chronos_timer_gettime(bad, &out), EINVAL);
        EXPECT_EQ(chronos_timer_getoverrun(bad, &overrun), EINVAL);
        EXPECT_EQ(chronos_timer_delete(bad), EINVAL);
    }
}

// ── arming ──────────────────────────────────────────────────────

TEST_F(posix_timer_test, settime_validates_its_arguments)
{
    const chronos_timer_t id = make();
    chronos_itimerspec v = spec(k_s);
    v.it_value.tv_nsec = 1'000'000'000;
    EXPECT_EQ(chronos_timer_settime(id, 0, &v, nullptr), EINVAL);
    v = spec(k_s);
    v.it_interval.tv_nsec = -1;
    EXPECT_EQ(chronos_timer_settime(id, 0, &v, nullptr), EINVAL);
    v = spec(k_s);
    v.it_value.tv_sec = -1;
    EXPECT_EQ(chronos_timer_settime(id, 0, &v, nullptr), EINVAL);
    v = spec(k_s);
    v.it_interval.tv_sec = -1;
    EXPECT_EQ(chronos_timer_settime(id, 0, &v, nullptr), EINVAL);
    EXPECT_EQ(chronos_timer_settime(id, 0, nullptr, nullptr), EINVAL);
    chronos_itimerspec out{};
    EXPECT_EQ(chronos_timer_gettime(id, nullptr), EINVAL);
    EXPECT_EQ(chronos_timer_getoverrun(id, nullptr), EINVAL);
    EXPECT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 0); // nothing was armed
}

TEST_F(posix_timer_test, relative_one_shot_counts_down_and_notifies_once)
{
    int tag = 0;
    const chronos_timer_t id = make(CLOCK_MONOTONIC, &tag);
    const chronos_itimerspec v = spec(k_s);
    ASSERT_EQ(chronos_timer_settime(id, 0, &v, nullptr), 0);
    chronos_itimerspec out{};
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), k_s);
    EXPECT_EQ(ns_of(out.it_interval), 0);

    advance(400 * k_ms);
    EXPECT_EQ(dispatch().events, 0U);
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 600 * k_ms);

    advance(600 * k_ms - 1);
    EXPECT_EQ(dispatch().events, 0U); // never early
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 1); // >= 1 ns while armed

    advance(1);
    EXPECT_EQ(dispatch().callbacks, 1U);
    ASSERT_EQ(log.values.size(), 1U);
    EXPECT_EQ(log.values[0], &tag);
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 0);
    advance(10 * k_s);
    EXPECT_EQ(dispatch().events, 0U);
    EXPECT_EQ(log.values.size(), 1U);
}

TEST_F(posix_timer_test, zero_value_disarms_and_old_value_reports_the_replaced_setting)
{
    const chronos_timer_t id = make();
    const chronos_itimerspec v = spec(2 * k_s, 500 * k_ms);
    chronos_itimerspec old{};
    ASSERT_EQ(chronos_timer_settime(id, 0, &v, &old), 0);
    EXPECT_EQ(ns_of(old.it_value), 0);
    EXPECT_EQ(ns_of(old.it_interval), 0);

    advance(500 * k_ms);
    const chronos_itimerspec off = spec(0, 7 * k_ms); // interval ignored when value is zero
    ASSERT_EQ(chronos_timer_settime(id, 0, &off, &old), 0);
    EXPECT_EQ(ns_of(old.it_value), 1'500 * k_ms);
    EXPECT_EQ(ns_of(old.it_interval), 500 * k_ms);
    chronos_itimerspec out{};
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 0);
    EXPECT_EQ(ns_of(out.it_interval), 0);
    advance(10 * k_s);
    EXPECT_EQ(dispatch().events, 0U);
}

TEST_F(posix_timer_test, periodic_timer_coalesces_missed_periods_into_the_overrun_count)
{
    const chronos_timer_t id = make();
    const chronos_itimerspec v = spec(10 * k_ms, 10 * k_ms);
    ASSERT_EQ(chronos_timer_settime(id, 0, &v, nullptr), 0);
    advance(10 * k_ms);
    EXPECT_EQ(dispatch().callbacks, 1U);
    int overrun = -1;
    ASSERT_EQ(chronos_timer_getoverrun(id, &overrun), 0);
    EXPECT_EQ(overrun, 0);

    advance(45 * k_ms); // expiries due at 20, 30, 40, 50 ms: one notification
    EXPECT_EQ(dispatch().callbacks, 1U);
    ASSERT_EQ(chronos_timer_getoverrun(id, &overrun), 0);
    EXPECT_EQ(overrun, 3);
    chronos_itimerspec out{};
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 5 * k_ms); // realigned to the 60 ms grid point
    EXPECT_EQ(ns_of(out.it_interval), 10 * k_ms);
    EXPECT_EQ(log.values.size(), 2U);
}

TEST_F(posix_timer_test, overrun_is_clamped_to_delaytimer_max)
{
    const chronos_timer_t id = make();
    const chronos_itimerspec v = spec(1, 1);
    ASSERT_EQ(chronos_timer_settime(id, 0, &v, nullptr), 0);
    advance(3 * k_s); // 3e9 expirations in one dispatch
    EXPECT_EQ(dispatch().callbacks, 1U);
    int overrun = 0;
    ASSERT_EQ(chronos_timer_getoverrun(id, &overrun), 0);
    EXPECT_EQ(overrun, CHRONOS_DELAYTIMER_MAX);
    EXPECT_LE(CHRONOS_DELAYTIMER_MAX, INT_MAX);
}

TEST_F(posix_timer_test, sigev_none_expires_silently)
{
    chronos_sigevent none{CHRONOS_SIGEV_NONE, nullptr, nullptr};
    chronos_timer_t id = 0;
    ASSERT_EQ(chronos_timer_create(CLOCK_MONOTONIC, &none, &id), 0);
    const chronos_itimerspec v = spec(k_ms);
    ASSERT_EQ(chronos_timer_settime(id, 0, &v, nullptr), 0);
    advance(k_ms);
    const timers::dispatch_result r = dispatch();
    EXPECT_EQ(r.events, 1U);
    EXPECT_EQ(r.callbacks, 0U);
    chronos_itimerspec out{};
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 0);
}

TEST_F(posix_timer_test, absolute_monotonic_deadline_and_past_deadlines)
{
    const chronos_timer_t id = make();
    const chronos_itimerspec v = spec(mono() + 3 * k_s);
    ASSERT_EQ(chronos_timer_settime(id, CHRONOS_TIMER_ABSTIME, &v, nullptr), 0);
    chronos_itimerspec out{};
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 3 * k_s);
    advance(3 * k_s);
    EXPECT_EQ(dispatch().callbacks, 1U);

    const chronos_itimerspec past = spec(mono() - k_s);
    ASSERT_EQ(chronos_timer_settime(id, CHRONOS_TIMER_ABSTIME, &past, nullptr), 0);
    EXPECT_EQ(dispatch().callbacks, 1U); // expires at the next dispatch
    EXPECT_EQ(log.values.size(), 2U);
}

TEST_F(posix_timer_test, absolute_realtime_timer_follows_realtime_steps)
{
    const chronos_timer_t id = make(CLOCK_REALTIME);
    const int64_t rt = provider.now(clock_id::realtime).value().count();
    const chronos_itimerspec v = spec(rt + 10 * k_s);
    ASSERT_EQ(chronos_timer_settime(id, CHRONOS_TIMER_ABSTIME, &v, nullptr), 0);

    // Realtime steps forward by 8 s: the deadline is now 2 s away.
    provider.set(clock_id::realtime, rt + 8 * k_s);
    sync_realtime();
    chronos_itimerspec out{};
    ASSERT_EQ(chronos_timer_gettime(id, &out), 0);
    EXPECT_EQ(ns_of(out.it_value), 2 * k_s);
    advance(2 * k_s);
    EXPECT_EQ(dispatch().callbacks, 1U);
}

TEST_F(posix_timer_test, relative_realtime_timer_ignores_realtime_steps)
{
    const chronos_timer_t id = make(CLOCK_REALTIME);
    const chronos_itimerspec v = spec(10 * k_s);
    ASSERT_EQ(chronos_timer_settime(id, 0, &v, nullptr), 0);
    provider.set(clock_id::realtime, provider.now(clock_id::realtime).value().count() + 8 * k_s);
    sync_realtime();
    advance(2 * k_s);
    EXPECT_EQ(dispatch().events, 0U);
    advance(8 * k_s);
    EXPECT_EQ(dispatch().callbacks, 1U);
}

TEST_F(posix_timer_test, deadline_beyond_the_nanosecond_range_is_einval)
{
    const chronos_timer_t id = make();
    chronos_itimerspec v = spec(0);
    v.it_value.tv_sec = static_cast<time_t>(INT64_MAX / k_s);
    v.it_value.tv_nsec = 999'999'999;
    EXPECT_EQ(chronos_timer_settime(id, 0, &v, nullptr), EINVAL);
}

TEST_F(posix_timer_test, relative_arming_without_a_clock_provider_is_enosys)
{
    const chronos_timer_t id = make();
    ASSERT_EQ(unregister_clock_provider(provider), errc::ok);
    const chronos_itimerspec v = spec(k_s);
    EXPECT_EQ(chronos_timer_settime(id, 0, &v, nullptr), ENOSYS);
    // Absolute monotonic arming needs no clock read.
    const chronos_itimerspec a = spec(mono() + k_s);
    EXPECT_EQ(chronos_timer_settime(id, CHRONOS_TIMER_ABSTIME, &a, nullptr), 0);
    ASSERT_EQ(register_clock_provider(provider), errc::ok);
}

TEST_F(posix_timer_test, notify_function_may_rearm_or_delete_its_own_timer)
{
    const chronos_timer_t rearm = make(CLOCK_MONOTONIC, reinterpret_cast<void*>(uintptr_t{1}));
    const chronos_timer_t once = make(CLOCK_MONOTONIC, reinterpret_cast<void*>(uintptr_t{2}));
    int rearms = 0;
    log.hook = [&](void* value) {
        const chronos_itimerspec again = spec(k_ms);
        if (value == reinterpret_cast<void*>(uintptr_t{1}) && rearms < 2)
        {
            ++rearms;
            EXPECT_EQ(chronos_timer_settime(rearm, 0, &again, nullptr), 0);
        }
        if (value == reinterpret_cast<void*>(uintptr_t{2}))
        {
            EXPECT_EQ(chronos_timer_delete(once), 0);
        }
    };
    const chronos_itimerspec v = spec(k_ms);
    ASSERT_EQ(chronos_timer_settime(rearm, 0, &v, nullptr), 0);
    ASSERT_EQ(chronos_timer_settime(once, 0, &v, nullptr), 0);
    for (int i = 0; i < 5; ++i)
    {
        advance(k_ms);
        (void)dispatch();
    }
    EXPECT_EQ(rearms, 2);
    EXPECT_EQ(log.values.size(), 4U); // rearm x3, once x1
    chronos_itimerspec out{};
    EXPECT_EQ(chronos_timer_gettime(once, &out), EINVAL);
    EXPECT_EQ(chronos_timer_delete(rearm), 0);
}

} // namespace
} // namespace chronos::compat
