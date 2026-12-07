// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/core/arithmetic.hpp"
#include "chronos/test/manual_counter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"
#include "chronos/timers/tickless.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

namespace chronos::timers
{
namespace
{

// Clockevent that follows the documented device contract against a manual counter: absolute
// masked deadline; past deadlines accepted (fire at once); otherwise min/max delta enforced.
class fake_device final : public clockevent::clockevent_device
{
public:
    fake_device(test::manual_counter& counter, uint64_t min_delta, uint64_t max_delta)
        : m_counter(counter)
    {
        m_info.source_frequency_hz = counter.info().frequency_hz;
        m_info.min_delta_ticks = min_delta;
        m_info.max_delta_ticks = max_delta;
    }

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override
    {
        return m_info;
    }
    void set_handler(clockevent::clockevent_handler* h) noexcept override
    {
        m_handler = h;
    }
    [[nodiscard]] errc program(ticks deadline) noexcept override
    {
        ++programs;
        const uint64_t mask = m_counter.info().mask();
        const uint64_t delta = (deadline.value - m_counter.read()) & mask;
        if (delta <= mask / 2U &&
            (delta < m_info.min_delta_ticks || delta > m_info.max_delta_ticks))
        {
            ++rejected;
            return errc::out_of_range;
        }
        armed = true;
        armed_at = deadline;
        return errc::ok;
    }
    void cancel() noexcept override
    {
        armed = false;
        ++cancels;
    }

    // Advance the counter to the armed deadline (or by max if unarmed) and raise the interrupt.
    void run_to_expiry()
    {
        const uint64_t mask = m_counter.info().mask();
        const uint64_t delta = (armed_at.value - m_counter.read()) & mask;
        if (delta <= mask / 2U)
        {
            m_counter.advance(delta);
        }
        armed = false;
        if (m_handler != nullptr)
        {
            m_handler->on_clockevent(ticks{m_counter.read()});
        }
    }

    bool armed{false};
    ticks armed_at{};
    uint32_t programs{0};
    uint32_t rejected{0};
    uint32_t cancels{0};

private:
    test::manual_counter& m_counter;
    clockevent::clockevent_info m_info{};
    clockevent::clockevent_handler* m_handler{nullptr};
};

struct recorder final : timer_callback
{
    std::vector<expiry_event> events;
    void on_timer(const expiry_event& e) noexcept override
    {
        events.push_back(e);
    }
};

struct rig
{
    explicit rig(uint64_t hz, uint64_t min_delta = 2, uint64_t max_delta = UINT32_MAX)
        : counter(hz)
        , tk(counter, lock, config())
        , device(counter, min_delta, max_delta)
    {
        EXPECT_EQ(tk.init(), errc::ok);
    }

    static timekeeping::timekeeper_config config()
    {
        timekeeping::timekeeper_config c;
        c.max_update_interval = std::chrono::seconds{100};
        return c;
    }

    test::manual_counter counter;
    core::null_lock lock;
    timekeeping::timekeeper tk;
    fake_device device;
};

TEST(tickless_programmer, never_programs_early_and_is_tight)
{
    for (const uint64_t hz : {32'768ULL, 1'000'000ULL, 19'200'000ULL, 1'000'000'000ULL})
    {
        rig r(hz);
        tickless_programmer prog(r.device, r.tk);
        std::mt19937_64 rng(hz);
        for (int i = 0; i < 300; ++i)
        {
            r.counter.advance(rng() % 1000);
            r.tk.update();
            const monotonic_time now = r.tk.monotonic_now();
            const monotonic_time deadline =
                now + nanoseconds{static_cast<int64_t>(rng() % 50'000'000)};
            const auto res = prog.program(deadline, now);
            ASSERT_EQ(res.status, errc::ok);
            if (res.state == program_state::clamped)
            {
                continue;
            }
            ASSERT_EQ(res.state, program_state::armed);
            // The programmed counter value is the first one at which monotonic reaches the
            // deadline: one tick earlier it has not.
            const uint64_t delta =
                (res.deadline.value - r.counter.read()) & r.counter.info().mask();
            if (delta > 0U)
            {
                r.counter.advance(delta - 1U);
                ASSERT_LT(r.tk.monotonic_now(), deadline) << "hz " << hz;
                r.counter.advance(1U);
            }
            ASSERT_GE(r.tk.monotonic_now(), deadline) << "hz " << hz;
        }
    }
}

TEST(tickless_programmer, clamps_to_device_max_delta_and_rearms)
{
    rig r(1'000'000, 2, 1000); // device reaches at most 1 ms ahead
    tickless_programmer prog(r.device, r.tk);
    EXPECT_LT(prog.max_ahead(), nanoseconds{1'000'000});
    EXPECT_GT(prog.max_ahead(), nanoseconds{990'000});
    const monotonic_time now = r.tk.monotonic_now();
    const monotonic_time deadline = now + std::chrono::milliseconds{5};
    int wakes = 0;
    program_result res = prog.program(deadline, now);
    while (res.state == program_state::clamped)
    {
        ASSERT_EQ(res.status, errc::ok);
        EXPECT_LT(res.target, deadline);
        r.device.run_to_expiry();
        r.tk.update();
        ++wakes;
        ASSERT_LT(r.tk.monotonic_now(), deadline);
        res = prog.program(deadline, r.tk.monotonic_now());
    }
    ASSERT_EQ(res.state, program_state::armed);
    r.device.run_to_expiry();
    r.tk.update();
    EXPECT_GE(r.tk.monotonic_now(), deadline);
    EXPECT_EQ(wakes, 5);
    EXPECT_EQ(r.device.rejected, 0U);
}

TEST(tickless_programmer, too_close_deadline_moves_later_never_earlier)
{
    rig r(1'000'000, 50, UINT32_MAX); // device needs 50 us lead
    tickless_programmer prog(r.device, r.tk);
    const monotonic_time now = r.tk.monotonic_now();
    const monotonic_time deadline = now + std::chrono::microseconds{3};
    const auto res = prog.program(deadline, now);
    ASSERT_EQ(res.state, program_state::armed);
    EXPECT_EQ(r.device.rejected, 1U);
    EXPECT_GE(res.target, deadline);
    EXPECT_GE(res.target, now + std::chrono::microseconds{50});
}

TEST(tickless_programmer, past_deadline_programs_now_and_empty_queue_cancels)
{
    rig r(1'000'000);
    r.counter.advance(10'000);
    r.tk.update();
    tickless_programmer prog(r.device, r.tk);
    const monotonic_time now = r.tk.monotonic_now();
    auto res = prog.program(now - std::chrono::microseconds{5}, now);
    EXPECT_EQ(res.state, program_state::armed);
    res = prog.program(monotonic_time{nanoseconds{timer_queue::k_no_deadline}}, now);
    EXPECT_EQ(res.state, program_state::idle);
    EXPECT_EQ(r.device.cancels, 1U);
    EXPECT_FALSE(r.device.armed);
}

TEST(tickless_wakeup, isr_flag_is_consumed_once)
{
    tickless_wakeup w;
    EXPECT_FALSE(w.consume());
    w.on_clockevent(ticks{1});
    w.on_clockevent(ticks{2});
    EXPECT_TRUE(w.consume());
    EXPECT_FALSE(w.consume());
    EXPECT_EQ(w.count(), 2U);
}

TEST(tickless_service, dispatches_on_wakeups_and_follows_realtime_steps)
{
    rig r(1'000'000, 2, 2'000'000); // 2 s device range
    static_timer_queue<8> q(r.lock);
    tickless_wakeup wake;
    r.device.set_handler(&wake);
    tickless_service svc(q, r.tk, r.device);
    recorder rec;

    ASSERT_EQ(r.tk.set_realtime(realtime_time{std::chrono::seconds{1'000}}), errc::ok);
    const auto rel = q.create({&rec, nullptr, periodic_policy::skip, 0}).value();
    const auto wall = q.create({&rec, nullptr, periodic_policy::skip, 0}).value();
    const monotonic_time t0 = r.tk.monotonic_now();
    ASSERT_EQ(q.arm_after(rel, t0, std::chrono::milliseconds{30}, std::chrono::milliseconds{30}),
              errc::ok);

    auto s = svc.service(16);
    EXPECT_EQ(s.realtime, errc::ok);
    // Absolute wall-clock timer at realtime 1000.100 s (100 ms from now).
    ASSERT_EQ(q.arm_at_realtime(wall, realtime_time{std::chrono::milliseconds{1'000'100}}),
              errc::ok);
    s = svc.service(16);
    ASSERT_EQ(s.program.state, program_state::armed);

    // First wake: the 30 ms periodic timer.
    r.device.run_to_expiry();
    r.tk.update();
    ASSERT_TRUE(wake.consume());
    s = svc.service(16);
    ASSERT_EQ(rec.events.size(), 1U);
    EXPECT_EQ(rec.events[0].handle, rel);
    EXPECT_GE(rec.events[0].now, rec.events[0].deadline);

    // Step realtime forward by 60 ms: the wall timer is now due at +40 ms, before the second
    // periodic expiry (+60 ms).
    ASSERT_EQ(r.tk.step_realtime(std::chrono::milliseconds{60}), errc::ok);
    s = svc.service(16);
    EXPECT_EQ(s.realtime, errc::ok);
    EXPECT_EQ(q.next_deadline().value(), t0 + std::chrono::milliseconds{40});
    r.device.run_to_expiry();
    r.tk.update();
    s = svc.service(16);
    ASSERT_EQ(rec.events.size(), 2U);
    EXPECT_EQ(rec.events[1].handle, wall);
    EXPECT_GE(r.tk.realtime_now(), realtime_time{std::chrono::milliseconds{1'000'100}});

    r.device.run_to_expiry();
    r.tk.update();
    s = svc.service(16);
    ASSERT_EQ(rec.events.size(), 3U);
    EXPECT_EQ(rec.events[2].handle, rel);
    EXPECT_EQ(rec.events[2].deadline, t0 + std::chrono::milliseconds{60});
    EXPECT_EQ(rec.events[2].lateness, nanoseconds{0});
}

} // namespace
} // namespace chronos::timers
