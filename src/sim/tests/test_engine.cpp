// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/engine.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

true_time at(nanoseconds d)
{
    return true_time{d};
}

TEST(engine, starts_idle_at_given_time)
{
    engine e{at(5s)};
    EXPECT_EQ(e.now(), at(5s));
    EXPECT_EQ(e.queued(), 0U);
    EXPECT_EQ(e.next_event_time(), true_time::max());
    EXPECT_FALSE(e.step());
}

TEST(engine, runs_events_in_time_order)
{
    engine e;
    std::vector<int> order;
    e.schedule_at(at(30ns), [&] { order.push_back(3); });
    e.schedule_at(at(10ns), [&] { order.push_back(1); });
    e.schedule_at(at(20ns), [&] { order.push_back(2); });
    EXPECT_EQ(e.run_all(100), 3U);
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(e.now(), at(30ns));
}

TEST(engine, simultaneous_events_run_by_priority_then_insertion_order)
{
    engine e;
    std::string order;
    e.schedule_at(at(1us), [&] { order += 'a'; });
    e.schedule_at(at(1us), [&] { order += 'b'; });
    e.schedule_at(at(1us), [&] { order += 'P'; }, -1);
    e.schedule_at(at(1us), [&] { order += 'c'; });
    e.schedule_at(at(1us), [&] { order += 'z'; }, 5);
    e.run_all(100);
    EXPECT_EQ(order, "Pabcz");
}

TEST(engine, events_scheduled_for_now_from_a_callback_run_after_current)
{
    engine e;
    std::string order;
    e.schedule_at(at(1us),
                  [&]
                  {
                      order += 'a';
                      e.schedule_after(0ns, [&] { order += 'c'; });
                  });
    e.schedule_at(at(1us), [&] { order += 'b'; });
    e.run_all(100);
    EXPECT_EQ(order, "abc");
}

TEST(engine, run_until_stops_at_boundary_and_sets_time)
{
    engine e;
    int ran = 0;
    e.schedule_at(at(10ns), [&] { ++ran; });
    e.schedule_at(at(20ns), [&] { ++ran; });
    e.schedule_at(at(21ns), [&] { ++ran; });
    EXPECT_EQ(e.run_until(at(20ns)), 2U);
    EXPECT_EQ(ran, 2);
    EXPECT_EQ(e.now(), at(20ns));
    EXPECT_EQ(e.run_for(100ns), 1U);
    EXPECT_EQ(e.now(), at(120ns));
}

TEST(engine, cancel_removes_pending_event)
{
    engine e;
    int ran = 0;
    const event_id id = e.schedule_after(5ns, [&] { ++ran; });
    EXPECT_TRUE(e.pending(id));
    EXPECT_TRUE(e.cancel(id));
    EXPECT_FALSE(e.pending(id));
    EXPECT_FALSE(e.cancel(id));
    e.run_for(10ns);
    EXPECT_EQ(ran, 0);
}

TEST(engine, periodic_event_keeps_id_and_can_cancel_itself)
{
    engine e;
    std::vector<int64_t> times;
    event_id id = 0;
    id = e.schedule_periodic(at(100ns), 50ns,
                             [&]
                             {
                                 times.push_back(e.now().time_since_epoch().count());
                                 if (times.size() == 4)
                                 {
                                     EXPECT_TRUE(e.cancel(id));
                                 }
                             });
    e.run_until(at(10us));
    EXPECT_EQ(times, (std::vector<int64_t>{100, 150, 200, 250}));
    EXPECT_FALSE(e.pending(id));
    EXPECT_EQ(e.queued(), 0U);
}

TEST(engine, periodic_event_cancelled_externally)
{
    engine e;
    int ran = 0;
    const event_id id = e.schedule_periodic(at(0ns), 10ns, [&] { ++ran; });
    e.run_until(at(25ns));
    EXPECT_EQ(ran, 3);
    EXPECT_TRUE(e.cancel(id));
    e.run_until(at(100ns));
    EXPECT_EQ(ran, 3);
}

TEST(engine, stop_returns_from_run)
{
    engine e;
    int ran = 0;
    e.schedule_at(at(1ns),
                  [&]
                  {
                      ++ran;
                      e.stop();
                  });
    e.schedule_at(at(2ns), [&] { ++ran; });
    EXPECT_EQ(e.run_until(at(10ns)), 1U);
    EXPECT_EQ(e.now(), at(1ns));
    EXPECT_EQ(e.run_until(at(10ns)), 1U);
    EXPECT_EQ(ran, 2);
}

TEST(engine, many_events_stay_ordered)
{
    engine e;
    int64_t last = -1;
    bool ordered = true;
    for (int64_t i = 0; i < 10000; ++i)
    {
        const int64_t t = (i * 7919) % 10007;
        e.schedule_at(at(nanoseconds{t}),
                      [&, t]
                      {
                          ordered = ordered && t >= last;
                          last = t;
                      });
    }
    EXPECT_EQ(e.run_all(1'000'000), 10000U);
    EXPECT_TRUE(ordered);
    EXPECT_EQ(e.events_run(), 10000U);
}

TEST(engine_death, scheduling_in_the_past_is_fatal)
{
    engine e{at(10ns)};
    EXPECT_DEATH(e.schedule_at(at(5ns), [] {}), "past");
}

} // namespace
} // namespace chronos::sim
