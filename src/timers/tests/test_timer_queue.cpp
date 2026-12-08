// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/timers/timer_queue.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace chronos::timers
{
namespace
{

constexpr monotonic_time at(int64_t ns)
{
    return monotonic_time{nanoseconds{ns}};
}

constexpr realtime_time rt(int64_t ns)
{
    return realtime_time{nanoseconds{ns}};
}

// Callback that records events and optionally runs an action against the queue.
struct recorder final : timer_callback
{
    std::vector<expiry_event> events;
    std::function<void(const expiry_event&)> action;

    void on_timer(const expiry_event& e) noexcept override
    {
        events.push_back(e);
        if (action)
        {
            action(e);
        }
    }
};

template <typename Index>
class timer_queue_test : public ::testing::Test
{
protected:
    static constexpr std::size_t k_capacity = 8;

    core::null_lock lock;
    std::array<timer_slot<Index>, k_capacity> storage{};
    basic_timer_queue<Index> q{std::span<timer_slot<Index>>(storage), lock};

    timer_handle make(const timer_config& cfg = {})
    {
        const auto h = q.create(cfg);
        EXPECT_TRUE(h.has_value());
        return h.value();
    }

    std::vector<expiry_event> drain(int64_t now)
    {
        std::vector<expiry_event> out;
        expiry_event e{};
        while (q.pop_expired(at(now), e))
        {
            out.push_back(e);
        }
        return out;
    }
};

using index_types = ::testing::Types<heap_index, wheel_index, list_index>;
TYPED_TEST_SUITE(timer_queue_test, index_types);

// ── handles ─────────────────────────────────────────────────────

TYPED_TEST(timer_queue_test, default_handle_is_invalid)
{
    EXPECT_EQ(this->q.arm_at(timer_handle{}, at(1)), errc::invalid_argument);
    EXPECT_EQ(this->q.arm_at(timer_handle{99, 1}, at(1)), errc::invalid_argument);
}

TYPED_TEST(timer_queue_test, destroyed_handle_is_stale_and_never_touches_reused_slot)
{
    const timer_handle a = this->make();
    ASSERT_TRUE(this->q.destroy(a).has_value());
    const timer_handle b = this->make();
    ASSERT_EQ(a.index, b.index); // LIFO free list reuses the slot
    ASSERT_NE(a.generation, b.generation);
    ASSERT_EQ(this->q.arm_at(b, at(100)), errc::ok);

    EXPECT_EQ(this->q.arm_at(a, at(5)), errc::stale);
    EXPECT_EQ(this->q.cancel(a).error(), errc::stale);
    EXPECT_EQ(this->q.destroy(a).error(), errc::stale);
    EXPECT_EQ(this->q.status(a).error(), errc::stale);

    const auto st = this->q.status(b);
    ASSERT_TRUE(st.has_value());
    EXPECT_TRUE(st.value().armed);
    EXPECT_EQ(st.value().next_expiry, at(100));
    EXPECT_EQ(this->q.stats().stale_handles, 3U);
}

TYPED_TEST(timer_queue_test, exhaustion_and_recovery)
{
    std::vector<timer_handle> hs;
    for (std::size_t i = 0; i < TestFixture::k_capacity; ++i)
    {
        hs.push_back(this->make());
    }
    EXPECT_EQ(this->q.create({}).error(), errc::no_resources);
    EXPECT_EQ(this->q.stats().exhausted, 1U);
    EXPECT_EQ(this->q.stats().high_water, TestFixture::k_capacity);
    ASSERT_TRUE(this->q.destroy(hs[3]).has_value());
    EXPECT_TRUE(this->q.create({}).has_value());
    EXPECT_EQ(this->q.create({}).error(), errc::no_resources);
}

// ── one-shot ────────────────────────────────────────────────────

TYPED_TEST(timer_queue_test, one_shot_never_fires_early)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(1000)), errc::ok);
    EXPECT_TRUE(this->drain(999).empty());
    const auto ev = this->drain(1000);
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].handle, h);
    EXPECT_EQ(ev[0].deadline, at(1000));
    EXPECT_EQ(ev[0].lateness, nanoseconds{0});
    EXPECT_TRUE(ev[0].last);
    EXPECT_FALSE(ev[0].periodic);
    EXPECT_FALSE(this->q.status(h).value().armed);
    EXPECT_TRUE(this->drain(5000).empty());
}

TYPED_TEST(timer_queue_test, arm_after_is_relative_to_supplied_now)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_after(h, at(500), nanoseconds{250}), errc::ok);
    EXPECT_EQ(this->q.next_deadline().value(), at(750));
    EXPECT_EQ(this->q.arm_after(h, at(0), nanoseconds{-1}), errc::invalid_argument);
    EXPECT_EQ(this->q.arm_after(h, at(INT64_MAX - 5), nanoseconds{10}), errc::overflow);
    EXPECT_EQ(this->q.arm_at(h, at(1), nanoseconds{-3}), errc::invalid_argument);
    EXPECT_EQ(this->q.next_deadline().value(), at(750)); // failed calls change nothing
}

TYPED_TEST(timer_queue_test, past_deadline_fires_at_next_dispatch)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(-50)), errc::ok);
    const auto ev = this->drain(10);
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].lateness, nanoseconds{60});
}

TYPED_TEST(timer_queue_test, reschedule_replaces_pending_expiry)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(100)), errc::ok);
    ASSERT_EQ(this->q.arm_at(h, at(300)), errc::ok);
    EXPECT_TRUE(this->drain(200).empty());
    EXPECT_EQ(this->drain(300).size(), 1U);
    ASSERT_EQ(this->q.arm_at(h, at(900)), errc::ok);
    ASSERT_EQ(this->q.arm_at(h, at(400)), errc::ok); // earlier reschedule
    EXPECT_EQ(this->q.next_deadline().value(), at(400));
    EXPECT_EQ(this->q.stats().armed, 1U);
}

TYPED_TEST(timer_queue_test, cancel_is_idempotent_and_reports_pending)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(100)), errc::ok);
    auto r = this->q.cancel(h);
    ASSERT_TRUE(r.has_value());
    EXPECT_TRUE(r.value().was_pending);
    r = this->q.cancel(h);
    EXPECT_FALSE(r.value().was_pending);
    EXPECT_TRUE(this->drain(1000).empty());
    EXPECT_EQ(this->q.next_deadline().error(), errc::not_found);
    EXPECT_EQ(this->q.peek_next_deadline().time_since_epoch().count(),
              basic_timer_queue<TypeParam>::k_no_deadline);
    // Handle still valid after cancel; reuse it.
    ASSERT_EQ(this->q.arm_at(h, at(2000)), errc::ok);
    EXPECT_EQ(this->drain(2000).size(), 1U);
}

TYPED_TEST(timer_queue_test, equal_deadlines_fire_in_arming_order)
{
    std::array<timer_handle, 5> hs{};
    for (auto& h : hs)
    {
        h = this->make();
    }
    for (const int i : {3, 0, 4, 1, 2})
    {
        ASSERT_EQ(this->q.arm_at(hs[static_cast<std::size_t>(i)], at(77)), errc::ok);
    }
    const auto ev = this->drain(77);
    ASSERT_EQ(ev.size(), 5U);
    const std::array<uint32_t, 5> expect{hs[3].index, hs[0].index, hs[4].index, hs[1].index,
                                         hs[2].index};
    for (std::size_t i = 0; i < 5; ++i)
    {
        EXPECT_EQ(ev[i].handle.index, expect[i]);
    }
}

TYPED_TEST(timer_queue_test, next_deadline_tracks_earliest_and_peek_matches)
{
    const timer_handle a = this->make();
    const timer_handle b = this->make();
    ASSERT_EQ(this->q.arm_at(a, at(5'000'000'000)), errc::ok);
    ASSERT_EQ(this->q.arm_at(b, at(3)), errc::ok);
    EXPECT_EQ(this->q.next_deadline().value(), at(3));
    EXPECT_EQ(this->q.peek_next_deadline(), at(3));
    ASSERT_TRUE(this->q.cancel(b).has_value());
    EXPECT_EQ(this->q.next_deadline().value(), at(5'000'000'000));
    EXPECT_EQ(this->q.peek_next_deadline(), at(5'000'000'000));
}

TYPED_TEST(timer_queue_test, extreme_deadlines_order_correctly)
{
    const timer_handle a = this->make();
    const timer_handle b = this->make();
    const timer_handle c = this->make();
    // INT64_MAX is the empty-queue / tickless cancel sentinel — not a legal deadline.
    EXPECT_EQ(this->q.arm_at(a, at(INT64_MAX)), errc::invalid_argument);
    ASSERT_EQ(this->q.arm_at(a, at(INT64_MAX - 1)), errc::ok);
    ASSERT_EQ(this->q.arm_at(b, at(INT64_MIN)), errc::ok);
    ASSERT_EQ(this->q.arm_at(c, at(0)), errc::ok);
    const auto ev = this->drain(INT64_MAX);
    ASSERT_EQ(ev.size(), 3U);
    EXPECT_EQ(ev[0].handle, b);
    EXPECT_EQ(ev[1].handle, c);
    EXPECT_EQ(ev[2].handle, a);
}

TYPED_TEST(timer_queue_test, sentinel_deadline_is_rejected_so_tickless_cannot_cancel_an_armed_timer)
{
    const timer_handle h = this->make();
    EXPECT_EQ(this->q.arm_at(h, at(basic_timer_queue<TypeParam>::k_no_deadline)),
              errc::invalid_argument);
    ASSERT_EQ(this->q.arm_at(h, at(100)), errc::ok);
    EXPECT_EQ(this->q.peek_next_deadline(), at(100));
}

// ── periodic policies ───────────────────────────────────────────

TYPED_TEST(timer_queue_test, periodic_on_time_keeps_grid)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(100), nanoseconds{100}), errc::ok);
    for (int64_t k = 1; k <= 5; ++k)
    {
        const auto ev = this->drain(k * 100 + 7);
        ASSERT_EQ(ev.size(), 1U);
        EXPECT_EQ(ev[0].deadline, at(k * 100));
        EXPECT_EQ(ev[0].lateness, nanoseconds{7});
        EXPECT_TRUE(ev[0].periodic);
        EXPECT_FALSE(ev[0].last);
        EXPECT_EQ(ev[0].missed, 0U);
    }
    EXPECT_EQ(this->q.next_deadline().value(), at(600));
}

TYPED_TEST(timer_queue_test, skip_drops_missed_periods_and_realigns)
{
    const timer_handle h = this->make({nullptr, nullptr, periodic_policy::skip, 16});
    ASSERT_EQ(this->q.arm_at(h, at(100), nanoseconds{100}), errc::ok);
    const auto ev = this->drain(450); // due: 100, 200, 300, 400
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].deadline, at(100));
    EXPECT_EQ(ev[0].lateness, nanoseconds{350});
    EXPECT_EQ(ev[0].missed, 3U);
    EXPECT_EQ(ev[0].expirations, 1U);
    EXPECT_EQ(this->q.next_deadline().value(), at(500));
    EXPECT_EQ(this->q.status(h).value().missed, 3U);
    EXPECT_EQ(this->q.stats().missed, 3U);
}

TYPED_TEST(timer_queue_test, coalesce_folds_expirations_into_one_event)
{
    const timer_handle h = this->make({nullptr, nullptr, periodic_policy::coalesce, 0});
    ASSERT_EQ(this->q.arm_at(h, at(100), nanoseconds{100}), errc::ok);
    const auto ev = this->drain(400); // 100, 200, 300, 400 all due (400 exactly)
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].expirations, 4U);
    EXPECT_EQ(ev[0].missed, 0U);
    EXPECT_EQ(this->q.status(h).value().last_overrun, 3U);
    EXPECT_EQ(this->q.status(h).value().expirations, 4U);
    EXPECT_EQ(this->q.next_deadline().value(), at(500));
}

TYPED_TEST(timer_queue_test, catch_up_replays_each_period_oldest_first)
{
    const timer_handle h = this->make({nullptr, nullptr, periodic_policy::catch_up, 16});
    ASSERT_EQ(this->q.arm_at(h, at(100), nanoseconds{100}), errc::ok);
    const auto ev = this->drain(430);
    ASSERT_EQ(ev.size(), 4U);
    for (std::size_t i = 0; i < 4; ++i)
    {
        EXPECT_EQ(ev[i].deadline, at(100 * static_cast<int64_t>(i + 1)));
        EXPECT_EQ(ev[i].lateness, nanoseconds{430 - 100 * static_cast<int64_t>(i + 1)});
        EXPECT_EQ(ev[i].missed, 0U);
    }
    EXPECT_EQ(this->q.next_deadline().value(), at(500));
}

TYPED_TEST(timer_queue_test, catch_up_is_bounded)
{
    const timer_handle h = this->make({nullptr, nullptr, periodic_policy::catch_up, 2});
    ASSERT_EQ(this->q.arm_at(h, at(10), nanoseconds{10}), errc::ok);
    const auto ev = this->drain(1005); // 100 periods due (10..1000)
    ASSERT_EQ(ev.size(), 3U);          // bound 2 => newest 3 expiries replayed
    EXPECT_EQ(ev[0].missed, 97U);
    EXPECT_EQ(ev[0].deadline, at(980));
    EXPECT_EQ(ev[1].deadline, at(990));
    EXPECT_EQ(ev[2].deadline, at(1000));
    EXPECT_EQ(this->q.next_deadline().value(), at(1010));
}

// P2: max_catch_up == 0 must not replay; one event with missed=k (skip-equivalent).
TYPED_TEST(timer_queue_test, catch_up_zero_bound_behaves_like_skip)
{
    const timer_handle h = this->make({nullptr, nullptr, periodic_policy::catch_up, 0});
    ASSERT_EQ(this->q.arm_at(h, at(10), nanoseconds{10}), errc::ok);
    const auto ev = this->drain(1005);
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].missed, 99U);
    EXPECT_EQ(ev[0].deadline, at(1000));
    EXPECT_EQ(this->q.next_deadline().value(), at(1010));
}

TYPED_TEST(timer_queue_test, periodic_overflow_ends_timer)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(INT64_MAX - 10), nanoseconds{100}), errc::ok);
    const auto ev = this->drain(INT64_MAX);
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_TRUE(ev[0].last);
    EXPECT_EQ(this->q.next_deadline().error(), errc::not_found);
}

// ── realtime ────────────────────────────────────────────────────

TYPED_TEST(timer_queue_test, realtime_step_forward_fires_absolute_timer_earlier)
{
    // realtime = monotonic + 1'000'000.
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{1'000'000}, 1), 0U);
    const timer_handle abs = this->make();
    const timer_handle rel = this->make();
    ASSERT_EQ(this->q.arm_at_realtime(abs, rt(1'005'000)), errc::ok); // mono 5000
    ASSERT_EQ(this->q.arm_after(rel, at(0), nanoseconds{6000}), errc::ok);
    EXPECT_EQ(this->q.next_deadline().value(), at(5000));
    EXPECT_EQ(this->q.status(abs).value().realtime_expiry, rt(1'005'000));

    // Step realtime forward by 3000 ns: the wall deadline is now 2000 ns of monotonic away.
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{1'003'000}, 2), 1U);
    EXPECT_EQ(this->q.next_deadline().value(), at(2000));
    const auto ev = this->drain(2000);
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].handle, abs);
    EXPECT_EQ(this->q.next_deadline().value(), at(6000)); // relative timer untouched
}

TYPED_TEST(timer_queue_test, realtime_step_backward_delays_absolute_timer)
{
    const timer_handle abs = this->make();
    ASSERT_EQ(this->q.arm_at_realtime(abs, rt(5000)), errc::ok);
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{-4000}, 1), 1U);
    EXPECT_TRUE(this->drain(8999).empty());
    EXPECT_EQ(this->drain(9000).size(), 1U);
}

TYPED_TEST(timer_queue_test, realtime_step_into_past_fires_immediately)
{
    const timer_handle abs = this->make();
    ASSERT_EQ(this->q.arm_at_realtime(abs, rt(5000)), errc::ok);
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{100'000}, 1), 1U);
    const auto ev = this->drain(10);
    ASSERT_EQ(ev.size(), 1U);
    EXPECT_EQ(ev[0].lateness, nanoseconds{10 - (5000 - 100'000)});
}

TYPED_TEST(timer_queue_test, periodic_realtime_timer_follows_wall_grid_across_steps)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at_realtime(h, rt(1000), nanoseconds{1000}), errc::ok);
    ASSERT_EQ(this->drain(1000).size(), 1U); // wall 1000
    EXPECT_EQ(this->q.status(h).value().realtime_expiry, rt(2000));
    // Wall clock jumps ahead by 500: the wall 2000 expiry is at monotonic 1500.
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{500}, 1), 1U);
    EXPECT_EQ(this->q.next_deadline().value(), at(1500));
    ASSERT_EQ(this->drain(1500).size(), 1U);
    EXPECT_EQ(this->q.next_deadline().value(), at(2500)); // wall 3000
}

TYPED_TEST(timer_queue_test, unchanged_offset_and_generation_is_a_no_op)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at_realtime(h, rt(5000)), errc::ok);
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{0}, 0), 0U);
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{0}, 1), 1U); // generation alone counts
    EXPECT_EQ(this->q.realtime_generation(), 1U);
}

TYPED_TEST(timer_queue_test, rearming_realtime_timer_as_monotonic_detaches_it)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at_realtime(h, rt(5000)), errc::ok);
    ASSERT_EQ(this->q.arm_at(h, at(7000)), errc::ok);
    EXPECT_EQ(this->q.set_realtime_offset(nanoseconds{100}, 1), 0U);
    EXPECT_FALSE(this->q.status(h).value().realtime);
    EXPECT_EQ(this->q.next_deadline().value(), at(7000));
}

TYPED_TEST(timer_queue_test, realtime_projection_overflow_is_rejected)
{
    ASSERT_EQ(this->q.set_realtime_offset(nanoseconds{-10}, 1), 0U);
    const timer_handle h = this->make();
    EXPECT_EQ(this->q.arm_at_realtime(h, rt(INT64_MAX)), errc::overflow);
}

// ── callback dispatch ───────────────────────────────────────────

TYPED_TEST(timer_queue_test, process_expired_invokes_callbacks_in_order_within_budget)
{
    recorder rec;
    std::array<timer_handle, 4> hs{};
    for (std::size_t i = 0; i < hs.size(); ++i)
    {
        hs[i] = this->make({&rec, &hs[i], periodic_policy::skip, 0});
        ASSERT_EQ(this->q.arm_at(hs[i], at(10 * static_cast<int64_t>(4 - i))), errc::ok);
    }
    auto r = this->q.process_expired(at(100), 3);
    EXPECT_EQ(r.status, errc::ok);
    EXPECT_EQ(r.events, 3U);
    EXPECT_EQ(r.callbacks, 3U);
    EXPECT_TRUE(r.more);
    r = this->q.process_expired(at(100), 3);
    EXPECT_EQ(r.events, 1U);
    EXPECT_FALSE(r.more);
    ASSERT_EQ(rec.events.size(), 4U);
    EXPECT_EQ(rec.events[0].handle, hs[3]);
    EXPECT_EQ(rec.events[0].context, &hs[3]);
    EXPECT_EQ(rec.events[3].handle, hs[0]);
    EXPECT_EQ(this->q.stats().callbacks, 4U);
}

TYPED_TEST(timer_queue_test, timers_without_callback_expire_silently)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(5)), errc::ok);
    const auto r = this->q.process_expired(at(5), 10);
    EXPECT_EQ(r.events, 1U);
    EXPECT_EQ(r.callbacks, 0U);
    EXPECT_EQ(this->q.status(h).value().expirations, 1U);
}

TYPED_TEST(timer_queue_test, callback_cancels_a_later_timer_due_in_same_batch)
{
    recorder rec;
    const timer_handle a = this->make({&rec, nullptr, periodic_policy::skip, 0});
    const timer_handle b = this->make({&rec, nullptr, periodic_policy::skip, 0});
    ASSERT_EQ(this->q.arm_at(a, at(10)), errc::ok);
    ASSERT_EQ(this->q.arm_at(b, at(20)), errc::ok);
    rec.action = [&](const expiry_event& e)
    {
        if (e.handle == a)
        {
            const auto r = this->q.cancel(b);
            EXPECT_TRUE(r.value().was_pending);
            EXPECT_FALSE(r.value().callback_active);
        }
    };
    const auto r = this->q.process_expired(at(100), 10);
    EXPECT_EQ(r.events, 1U);
    ASSERT_EQ(rec.events.size(), 1U);
    EXPECT_EQ(rec.events[0].handle, a);
}

TYPED_TEST(timer_queue_test, periodic_callback_cancels_itself)
{
    recorder rec;
    const timer_handle h = this->make({&rec, nullptr, periodic_policy::catch_up, 8});
    ASSERT_EQ(this->q.arm_at(h, at(10), nanoseconds{10}), errc::ok);
    rec.action = [&](const expiry_event& e)
    {
        const auto r = this->q.cancel(e.handle);
        EXPECT_TRUE(r.value().was_pending);     // the next period was already queued
        EXPECT_TRUE(r.value().callback_active); // we are inside it
    };
    const auto r = this->q.process_expired(at(100), 50); // 10 periods due
    EXPECT_EQ(r.events, 1U);
    EXPECT_EQ(rec.events.size(), 1U);
    EXPECT_FALSE(this->q.status(h).value().armed);
    EXPECT_FALSE(this->q.status(h).value().callback_active);
}

TYPED_TEST(timer_queue_test, callback_reschedules_itself)
{
    recorder rec;
    const timer_handle h = this->make({&rec, nullptr, periodic_policy::skip, 0});
    ASSERT_EQ(this->q.arm_at(h, at(10)), errc::ok);
    int fired = 0;
    rec.action = [&](const expiry_event& e)
    {
        if (++fired < 3)
        {
            EXPECT_EQ(this->q.arm_at(e.handle, e.deadline + nanoseconds{5}), errc::ok);
        }
    };
    const auto r = this->q.process_expired(at(100), 10);
    EXPECT_EQ(r.events, 3U);
    ASSERT_EQ(rec.events.size(), 3U);
    EXPECT_EQ(rec.events[2].deadline, at(20));
}

TYPED_TEST(timer_queue_test, callback_destroys_itself_and_slot_recycles_after_return)
{
    recorder rec;
    const timer_handle h = this->make({&rec, nullptr, periodic_policy::skip, 0});
    ASSERT_EQ(this->q.arm_at(h, at(10), nanoseconds{10}), errc::ok);
    timer_handle created_inside{};
    rec.action = [&](const expiry_event& e)
    {
        const auto r = this->q.destroy(e.handle);
        ASSERT_TRUE(r.has_value());
        EXPECT_TRUE(r.value().was_pending);
        EXPECT_TRUE(r.value().callback_active);
        EXPECT_EQ(this->q.status(e.handle).error(), errc::stale);
        // The slot is not reused while its callback runs.
        const auto n = this->q.create({});
        ASSERT_TRUE(n.has_value());
        EXPECT_NE(n.value().index, e.handle.index);
        created_inside = n.value();
    };
    EXPECT_EQ(this->q.process_expired(at(100), 10).events, 1U);
    EXPECT_EQ(this->q.stats().allocated, 1U);
    // After the callback returned, the destroyed slot is free again.
    ASSERT_TRUE(this->q.destroy(created_inside).has_value());
    const auto again = this->q.create({});
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(this->q.status(h).error(), errc::stale);
}

TYPED_TEST(timer_queue_test, process_expired_is_not_reentrant)
{
    recorder rec;
    const timer_handle h = this->make({&rec, nullptr, periodic_policy::skip, 0});
    ASSERT_EQ(this->q.arm_at(h, at(10)), errc::ok);
    errc inner = errc::ok;
    rec.action = [&](const expiry_event&) { inner = this->q.process_expired(at(100), 10).status; };
    EXPECT_EQ(this->q.process_expired(at(100), 10).status, errc::ok);
    EXPECT_EQ(inner, errc::busy);
    // The flag is released afterwards.
    EXPECT_EQ(this->q.process_expired(at(100), 10).status, errc::ok);
}

TYPED_TEST(timer_queue_test, is_current_detects_superseded_events)
{
    const timer_handle h = this->make();
    ASSERT_EQ(this->q.arm_at(h, at(10), nanoseconds{10}), errc::ok);
    expiry_event e{};
    ASSERT_TRUE(this->q.pop_expired(at(10), e));
    EXPECT_TRUE(this->q.is_current(e)); // periodic continuation keeps the arming
    ASSERT_TRUE(this->q.cancel(h).has_value());
    EXPECT_FALSE(this->q.is_current(e));
    ASSERT_EQ(this->q.arm_at(h, at(30)), errc::ok);
    ASSERT_TRUE(this->q.pop_expired(at(30), e));
    EXPECT_TRUE(this->q.is_current(e));
    ASSERT_EQ(this->q.arm_at(h, at(50)), errc::ok);
    EXPECT_FALSE(this->q.is_current(e));
    ASSERT_TRUE(this->q.pop_expired(at(50), e));
    ASSERT_TRUE(this->q.destroy(h).has_value());
    EXPECT_FALSE(this->q.is_current(e));
}

TYPED_TEST(timer_queue_test, collect_expired_fills_span_in_order)
{
    std::array<timer_handle, 6> hs{};
    for (std::size_t i = 0; i < hs.size(); ++i)
    {
        hs[i] = this->make();
        ASSERT_EQ(this->q.arm_at(hs[i], at(static_cast<int64_t>(60 - 10 * i))), errc::ok);
    }
    std::array<expiry_event, 4> out{};
    ASSERT_EQ(this->q.collect_expired(at(45), out), 4U); // 10,20,30,40 due
    EXPECT_EQ(out[0].handle, hs[5]);
    EXPECT_EQ(out[3].handle, hs[2]);
    ASSERT_EQ(this->q.collect_expired(at(45), out), 0U);
    ASSERT_EQ(this->q.collect_expired(at(100), out), 2U);
}

// ── status and statistics ───────────────────────────────────────

TYPED_TEST(timer_queue_test, status_reports_gettime_fields)
{
    const timer_handle h = this->make({nullptr, nullptr, periodic_policy::coalesce, 0});
    ASSERT_EQ(this->q.arm_at(h, at(1000), nanoseconds{250}), errc::ok);
    const auto st = this->q.status(h).value();
    EXPECT_TRUE(st.armed);
    EXPECT_EQ(st.next_expiry, at(1000));
    EXPECT_EQ(st.period, nanoseconds{250});
    EXPECT_EQ(st.policy, periodic_policy::coalesce);
}

TYPED_TEST(timer_queue_test, lateness_statistics)
{
    const timer_handle h = this->make();
    for (const int64_t late : {0, 1, 3, 1000})
    {
        ASSERT_EQ(this->q.arm_at(h, at(10'000)), errc::ok);
        ASSERT_EQ(this->drain(10'000 + late).size(), 1U);
    }
    const auto s = this->q.stats();
    EXPECT_EQ(s.events, 4U);
    EXPECT_EQ(s.lateness.samples, 4U);
    EXPECT_EQ(s.lateness.min, nanoseconds{0});
    EXPECT_EQ(s.lateness.max, nanoseconds{1000});
    EXPECT_EQ(s.lateness.sum_ns, 1004U);
    EXPECT_EQ(s.lateness.mean(), nanoseconds{251});
    EXPECT_EQ(s.lateness.histogram[0], 1U);  // 0
    EXPECT_EQ(s.lateness.histogram[1], 1U);  // 1
    EXPECT_EQ(s.lateness.histogram[2], 1U);  // 3
    EXPECT_EQ(s.lateness.histogram[10], 1U); // 1000 (bit width 10)
    EXPECT_EQ(this->q.status(h).value().max_lateness, nanoseconds{1000});
    this->q.reset_stats();
    EXPECT_EQ(this->q.stats().events, 0U);
    EXPECT_EQ(this->q.stats().allocated, 1U);
}

TEST(static_timer_queue, owns_storage_and_uses_default_index)
{
    core::null_lock lock;
    static_timer_queue<3> q(lock);
    EXPECT_EQ(q.capacity(), 3U);
    const auto a = q.create({});
    ASSERT_TRUE(a.has_value());
    ASSERT_EQ(q.arm_at(a.value(), at(5)), errc::ok);
    expiry_event e{};
    EXPECT_TRUE(q.pop_expired(at(5), e));
    EXPECT_TRUE(q.create({}).has_value());
    EXPECT_TRUE(q.create({}).has_value());
    EXPECT_EQ(q.create({}).error(), errc::no_resources);
}

TEST(wheel_index, long_idle_gaps_and_far_deadlines)
{
    core::null_lock lock;
    static_timer_queue<16, wheel_index> q(lock);
    std::array<timer_handle, 4> hs{};
    const std::array<int64_t, 4> when{5, 1'000'000'000'000LL, 1'000'000'000'001LL, 3'000'000};
    for (std::size_t i = 0; i < hs.size(); ++i)
    {
        hs[i] = q.create({}).value();
        ASSERT_EQ(q.arm_at(hs[i], at(when[i])), errc::ok);
    }
    expiry_event e{};
    ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
    EXPECT_EQ(e.handle, hs[0]);
    ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
    EXPECT_EQ(e.handle, hs[3]);
    // Insert below the wheel's reference after it advanced: goes to the overdue list.
    ASSERT_EQ(q.arm_at(hs[0], at(7)), errc::ok);
    EXPECT_EQ(q.next_deadline().value(), at(7));
    ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
    EXPECT_EQ(e.handle, hs[0]);
    ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
    EXPECT_EQ(e.handle, hs[1]);
    ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
    EXPECT_EQ(e.handle, hs[2]);
    EXPECT_FALSE(q.pop_expired(at(INT64_MAX), e));
}

// Many past-base arms after the reference advances stay ordered on the overdue list without
// an O(n) rebuild of the armed future timers.
TEST(wheel_index, many_past_base_inserts_keep_order_without_rebuild)
{
    core::null_lock lock;
    static_timer_queue<64, wheel_index> q(lock);
    std::array<timer_handle, 32> future{};
    std::array<timer_handle, 32> past{};
    for (std::size_t i = 0; i < future.size(); ++i)
    {
        future[i] = q.create({}).value();
        ASSERT_EQ(q.arm_at(future[i], at(1'000'000 + static_cast<int64_t>(i) * 1'000)), errc::ok);
    }
    expiry_event e{};
    ASSERT_TRUE(q.pop_expired(at(1'000'000), e));
    EXPECT_EQ(e.handle, future[0]);
    for (std::size_t i = 0; i < past.size(); ++i)
    {
        past[i] = q.create({}).value();
        ASSERT_EQ(q.arm_at(past[i], at(100 - static_cast<int64_t>(i))), errc::ok);
        EXPECT_EQ(q.next_deadline().value(), at(100 - static_cast<int64_t>(i)));
    }
    for (std::size_t i = 0; i < past.size(); ++i)
    {
        ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
        EXPECT_EQ(e.handle, past[past.size() - 1U - i]);
    }
}

} // namespace
} // namespace chronos::timers

namespace chronos::timers
{
namespace
{

// Decreasing deadlines below the wheel reference accumulate on the sorted overdue list;
// order must stay exact throughout (no whole-wheel rebuild).
TEST(wheel_index, decreasing_inserts_rebuild_and_keep_order)
{
    core::null_lock lock;
    static_timer_queue<256, wheel_index> q(lock);
    std::vector<timer_handle> hs;
    for (int64_t i = 0; i < 256; ++i)
    {
        hs.push_back(q.create({}).value());
        ASSERT_EQ(q.arm_at(hs.back(), at(1'000'000'000 - i * 997)), errc::ok);
        ASSERT_EQ(q.next_deadline().value(), at(1'000'000'000 - i * 997));
    }
    expiry_event e{};
    for (int64_t i = 255; i >= 0; --i)
    {
        ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
        EXPECT_EQ(e.handle, hs[static_cast<std::size_t>(i)]);
        // Re-insert some below the advancing reference while draining.
        if (i % 3 == 0 && i > 10)
        {
            ASSERT_EQ(q.arm_at(e.handle, at(5 - i)), errc::ok);
            ASSERT_TRUE(q.pop_expired(at(INT64_MAX), e));
            EXPECT_EQ(e.handle, hs[static_cast<std::size_t>(i)]);
        }
    }
    EXPECT_FALSE(q.pop_expired(at(INT64_MAX), e));
}

} // namespace
} // namespace chronos::timers
