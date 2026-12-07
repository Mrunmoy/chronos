// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/sim_clockevent.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

struct recorder final : clockevent::clockevent_handler
{
    explicit recorder(engine& e)
        : eng(e)
    {
    }
    void on_clockevent(ticks now) noexcept override
    {
        counts.push_back(now.value);
        times.push_back(eng.now());
    }
    engine& eng;
    std::vector<uint64_t> counts;
    std::vector<true_time> times;
};

struct fixture
{
    explicit fixture(double ppm = 0.0, uint32_t width = 32)
        : osc(make_osc(ppm))
        , cs(eng, osc, make_cs(width))
    {
    }
    static oscillator_config make_osc(double ppm)
    {
        oscillator_config c;
        c.nominal_hz = 1'000'000;
        c.offset_ppm = ppm;
        return c;
    }
    static sim_clocksource_config make_cs(uint32_t width)
    {
        sim_clocksource_config c;
        c.width_bits = width;
        return c;
    }
    engine eng;
    oscillator osc;
    sim_clocksource cs;
};

TEST(sim_clockevent, fires_when_counter_reaches_deadline_plus_latency)
{
    fixture f{100.0}; // counter runs fast: 1000 ticks take 999.9 us
    sim_clockevent_config cfg;
    cfg.irq_latency = 3us;
    sim_clockevent ce{f.eng, f.cs, cfg};
    recorder r{f.eng};
    ce.set_handler(&r);
    ASSERT_EQ(ce.program(ticks{1000}), errc::ok);
    EXPECT_TRUE(ce.armed());
    f.eng.run_for(10ms);
    ASSERT_EQ(r.times.size(), 1U);
    const true_time irq = f.osc.time_at_ticks(1000);
    EXPECT_EQ(r.times[0], irq + 3us);
    EXPECT_LT(irq, true_time{1ms});
    EXPECT_GE(r.counts[0], 1000U);
    EXPECT_EQ(ce.stats().fired, 1U);
    EXPECT_FALSE(ce.armed());
}

TEST(sim_clockevent, past_and_present_deadlines_fire_immediately)
{
    fixture f;
    sim_clockevent ce{f.eng, f.cs, {}};
    recorder r{f.eng};
    ce.set_handler(&r);
    f.eng.run_for(5ms);
    ASSERT_EQ(ce.program(ticks{4000}), errc::ok); // in the past
    f.eng.run_for(0ns);
    ASSERT_EQ(r.times.size(), 1U);
    EXPECT_EQ(r.times[0], true_time{5ms});
    ASSERT_EQ(ce.program(ticks{f.cs.read()}), errc::ok); // exactly now
    f.eng.run_for(0ns);
    EXPECT_EQ(r.times.size(), 2U);
    EXPECT_EQ(ce.stats().immediate, 2U);
}

TEST(sim_clockevent, rejects_deltas_outside_min_and_max)
{
    fixture f;
    sim_clockevent_config cfg;
    cfg.min_delta_ticks = 10;
    cfg.max_delta_ticks = 1'000'000;
    sim_clockevent ce{f.eng, f.cs, cfg};
    EXPECT_EQ(ce.info().min_delta_ticks, 10U);
    EXPECT_EQ(ce.info().max_delta_ticks, 1'000'000U);
    EXPECT_EQ(ce.program(ticks{5}), errc::out_of_range);
    EXPECT_EQ(ce.program(ticks{1'000'001}), errc::out_of_range);
    EXPECT_EQ(ce.program(ticks{10}), errc::ok);
    EXPECT_EQ(ce.stats().rejected, 2U);
}

TEST(sim_clockevent, deadline_across_counter_wrap)
{
    fixture f{0.0, 16};
    sim_clockevent ce{f.eng, f.cs, {}};
    recorder r{f.eng};
    ce.set_handler(&r);
    f.eng.run_for(60ms); // counter at 60000 of 65536
    const uint64_t deadline = (60'000U + 10'000U) & 0xFFFFU;
    ASSERT_EQ(ce.program(ticks{deadline}), errc::ok);
    f.eng.run_for(20ms);
    ASSERT_EQ(r.times.size(), 1U);
    EXPECT_EQ(r.times[0], true_time{70ms});
    EXPECT_EQ(r.counts[0], deadline);
}

TEST(sim_clockevent, reprogram_replaces_and_cancel_disarms)
{
    fixture f;
    sim_clockevent ce{f.eng, f.cs, {}};
    recorder r{f.eng};
    ce.set_handler(&r);
    ASSERT_EQ(ce.program(ticks{5000}), errc::ok);
    ASSERT_EQ(ce.program(ticks{2000}), errc::ok);
    f.eng.run_for(10ms);
    ASSERT_EQ(r.times.size(), 1U);
    EXPECT_EQ(r.times[0], true_time{2ms});
    ASSERT_EQ(ce.program(ticks{20'000}), errc::ok);
    ce.cancel();
    f.eng.run_for(20ms);
    EXPECT_EQ(r.times.size(), 1U);
    EXPECT_EQ(ce.stats().cancelled, 2U);
}

TEST(sim_clockevent, removed_handler_is_never_called)
{
    fixture f;
    sim_clockevent ce{f.eng, f.cs, {}};
    recorder r{f.eng};
    ce.set_handler(&r);
    ASSERT_EQ(ce.program(ticks{100}), errc::ok);
    ce.set_handler(nullptr);
    f.eng.run_for(1ms);
    EXPECT_TRUE(r.times.empty());
}

// Clear the handler after the counter deadline but before irq_latency elapses: the armed
// expiry still runs, but must not call a removed handler (CHR-CE-004 race window).
TEST(sim_clockevent, handler_removed_during_irq_latency_is_not_called)
{
    fixture f;
    sim_clockevent_config cfg;
    cfg.irq_latency = 10us;
    sim_clockevent ce{f.eng, f.cs, cfg};
    recorder r{f.eng};
    ce.set_handler(&r);
    ASSERT_EQ(ce.program(ticks{100}), errc::ok); // 100 us counter + 10 us latency
    f.eng.schedule_at(true_time{105us},
                      [&]
                      {
                          ce.set_handler(nullptr);
                      });
    f.eng.run_for(1ms);
    EXPECT_TRUE(r.times.empty());
    EXPECT_EQ(ce.stats().fired, 0U);
    EXPECT_FALSE(ce.armed());
}

TEST(sim_clockevent, missed_interrupt_injection)
{
    fixture f;
    sim_clockevent ce{f.eng, f.cs, {}};
    recorder r{f.eng};
    ce.set_handler(&r);
    ce.miss_next(1);
    ASSERT_EQ(ce.program(ticks{100}), errc::ok);
    f.eng.run_for(1ms);
    EXPECT_TRUE(r.times.empty());
    EXPECT_EQ(ce.stats().missed, 1U);
    ASSERT_EQ(ce.program(ticks{2000}), errc::ok);
    f.eng.run_for(2ms);
    EXPECT_EQ(r.times.size(), 1U);
}

TEST(sim_clockevent, random_misses_and_jitter_follow_seed)
{
    fixture f;
    sim_clockevent_config cfg;
    cfg.miss_probability = 0.25;
    cfg.irq_latency = 2us;
    cfg.irq_jitter = 3us;
    cfg.seed = 77;
    sim_clockevent ce{f.eng, f.cs, cfg};
    recorder r{f.eng};
    ce.set_handler(&r);
    int programmed = 0;
    for (int i = 0; i < 4000; ++i)
    {
        const uint64_t now = f.cs.read();
        ASSERT_EQ(ce.program(ticks{now + 50}), errc::ok);
        ++programmed;
        const true_time due = f.eng.now() + 50us;
        f.eng.run_for(100us);
        if (!r.times.empty() && r.times.back() >= due)
        {
            const auto late = r.times.back() - due;
            ASSERT_GE(late, 2us);
            ASSERT_LE(late, 5us);
        }
    }
    const double miss_rate = static_cast<double>(ce.stats().missed) / programmed;
    EXPECT_NEAR(miss_rate, 0.25, 0.03);
    EXPECT_EQ(ce.stats().missed + ce.stats().fired, static_cast<uint64_t>(programmed));
}

} // namespace
} // namespace chronos::sim
