// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Accelerated simulation (ctest label "stress"): millions of timer operations on each timer
// queue index (heap, wheel, list) driven through the tickless glue by a simulated clockevent
// with interrupt latency, jitter and lost interrupts, while the timekeeper's frequency is
// re-adjusted and realtime is stepped. Virtual time only.
//
// A shadow model tracks every timer. Checked for every expiry:
// * the timer is armed in the model (nothing fires after cancel, a one-shot fires once);
// * monotonic timers report exactly the deadline they were armed for; periodic timers follow
//   deadline + (expirations + missed) * period;
// * nothing fires early: monotonic now >= deadline, and realtime now >= the realtime deadline
//   for realtime-armed timers;
// * lateness of monotonic timers stays below the event loop's 100 ms backstop period (the
//   only recovery path after a lost interrupt).
// At the end every armed one-shot must have fired (no timer lost) and every periodic timer
// must have fired within its last period.

#include "stress_support.hpp"

#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/random.hpp"
#include "chronos/sim/sim_clockevent.hpp"
#include "chronos/sim/sim_clocksource.hpp"
#include "chronos/sim/timekeeper_driver.hpp"
#include "chronos/timers/tickless.hpp"
#include "chronos/timers/timer_queue.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace chronos::stress
{
namespace
{

using namespace std::chrono_literals;
using sim::true_time;
using timers::periodic_policy;

constexpr uint32_t k_timers = 256;
constexpr int64_t k_ms = 1'000'000;
constexpr int64_t k_backstop_ns = 100 * k_ms;

struct timer_model
{
    timers::timer_handle handle{};
    periodic_policy policy{periodic_policy::skip};
    bool armed{false};
    bool realtime{false};
    int64_t deadline{0};    // monotonic ns (monotonic timers)
    int64_t rt_deadline{0}; // realtime ns (realtime timers)
    int64_t period{0};
    int64_t last_fire_true{0};
    uint64_t fired{0};
};

struct counters
{
    uint64_t actions{0};
    uint64_t fired{0};
    uint64_t unexpected{0};
    uint64_t wrong_deadline{0};
    uint64_t early{0};
    uint64_t over_backstop{0};
    uint64_t late_over_1ms{0};
    uint64_t catch_up_dropped{0};
    uint64_t lost{0};
    uint64_t stale_periodic{0};
    int64_t max_lateness{0};
};

template <typename Index>
class harness final : public timers::timer_callback, public clockevent::clockevent_handler
{
public:
    using queue_type = timers::basic_timer_queue<Index>;

    explicit harness(uint64_t seed)
        : m_osc(make_osc(seed))
        , m_counter(m_eng, m_osc, make_cs())
        , m_drv(m_eng, m_counter)
        , m_device(m_eng, m_counter, make_ce(seed))
        , m_slots(k_timers)
        , m_queue(std::span<timers::timer_slot<Index>>(m_slots), m_lock)
        , m_svc(m_queue, m_drv.tk(), m_device)
        , m_rng(seed, 3)
    {
        EXPECT_EQ(m_drv.start(500ms), errc::ok);
        EXPECT_EQ(m_drv.tk().set_realtime(realtime_time{nanoseconds{1'767'225'600LL * 1'000'000'000}}),
                  errc::ok);
        m_device.set_handler(this);
        m_models.resize(k_timers);
        for (uint32_t i = 0; i < k_timers; ++i)
        {
            timer_model& m = m_models[i];
            m.policy = static_cast<periodic_policy>(i % 3U);
            timers::timer_config tc{};
            tc.callback = this;
            tc.context = &m;
            tc.policy = m.policy;
            tc.max_catch_up = 1'000'000;
            m.handle = m_queue.create(tc).value();
        }
    }

    void run(int64_t duration_ns)
    {
        const sim::event_id actions = m_eng.schedule_after(1ms, [this] { action(); });
        m_action_event = actions;
        m_eng.schedule_periodic(true_time{0s}, nanoseconds{k_backstop_ns}, [this] { service(); }, 20);
        m_eng.schedule_periodic(true_time{7min}, 7min, [this] {
            const auto ppb = static_cast<int64_t>(m_rng.below(600'001)) - 300'000;
            EXPECT_EQ(m_drv.tk().set_frequency(frequency_offset::from_ppb(ppb)), errc::ok);
            service();
        });
        m_eng.schedule_periodic(true_time{13min}, 13min, [this] {
            const auto ms = static_cast<int64_t>(m_rng.below(6'001)) - 3'000;
            EXPECT_EQ(m_drv.tk().step_realtime(nanoseconds{ms * k_ms}), errc::ok);
            service();
        });
        m_eng.run_until(true_time{nanoseconds{duration_ns}});
        m_eng.cancel(m_action_event);
        // Drain: the longest deadline is 2 s ahead (plus a 3 s realtime step); then check.
        m_eng.run_for(6s);
        const int64_t end = m_eng.now().time_since_epoch().count();
        for (const timer_model& m : m_models)
        {
            if (m.armed && m.period == 0)
            {
                ++c.lost;
            }
            if (m.armed && m.period != 0 &&
                end - m.last_fire_true > m.period + k_backstop_ns + 2 * k_ms)
            {
                ++c.stale_periodic;
            }
        }
    }

    // ── clockevent handler (interrupt context): only wake the event loop ──
    void on_clockevent(ticks /*now*/) noexcept override
    {
        m_eng.schedule_after(0ns, [this] { service(); }, 20);
    }

    // ── timer callback (event-loop context) ──
    void on_timer(const timers::expiry_event& e) noexcept override
    {
        auto& m = *static_cast<timer_model*>(e.context);
        ++c.fired;
        ++m.fired;
        m.last_fire_true = m_eng.now().time_since_epoch().count();
        timekeeping::timekeeper& tk = m_drv.tk();
        if (!m.armed)
        {
            ++c.unexpected;
            return;
        }
        if (e.now < e.deadline || tk.monotonic_now() < e.deadline)
        {
            ++c.early;
        }
        if (m.realtime)
        {
            if (tk.realtime_now().time_since_epoch().count() < m.rt_deadline)
            {
                ++c.early;
            }
        }
        else
        {
            if (e.deadline.time_since_epoch().count() != m.deadline)
            {
                ++c.wrong_deadline;
            }
            const int64_t late = e.lateness.count();
            c.max_lateness = std::max(c.max_lateness, late);
            c.over_backstop += late > k_backstop_ns + k_ms ? 1U : 0U;
            c.late_over_1ms += late > k_ms ? 1U : 0U;
        }
        if (m.period == 0)
        {
            m.armed = false;
            return;
        }
        if (m.policy == periodic_policy::catch_up && e.missed != 0U)
        {
            ++c.catch_up_dropped;
        }
        m.deadline += m.period * static_cast<int64_t>(e.expirations + e.missed);
    }

    counters c{};

private:
    static sim::oscillator_config make_osc(uint64_t seed)
    {
        sim::oscillator_config oc;
        oc.nominal_hz = 24'000'000;
        oc.offset_ppm = 20.0;
        oc.random_walk_ppm_per_sqrt_s = 0.001;
        oc.seed = sim::derive_seed(seed, 1);
        oc.segment = 1s;
        return oc;
    }
    static sim::sim_clocksource_config make_cs()
    {
        sim::sim_clocksource_config cc;
        cc.width_bits = 32;
        return cc;
    }
    static sim::sim_clockevent_config make_ce(uint64_t seed)
    {
        sim::sim_clockevent_config ce;
        ce.min_delta_ticks = 8;
        ce.irq_latency = 2us;
        ce.irq_jitter = 3us;
        ce.miss_probability = 0.002;
        ce.seed = sim::derive_seed(seed, 2);
        return ce;
    }

    void service()
    {
        for (int i = 0; i < 64; ++i)
        {
            const timers::service_result r = m_svc.service(32);
            EXPECT_NE(r.program.state, timers::program_state::failed);
            if (!r.dispatch.more)
            {
                return;
            }
        }
        ADD_FAILURE() << "dispatch did not drain";
    }

    void arm(timer_model& m)
    {
        timekeeping::timekeeper& tk = m_drv.tk();
        const monotonic_time now = tk.monotonic_now();
        const uint64_t kind = m_rng.below(10);
        if (kind < 7U)
        {
            const nanoseconds delay{static_cast<int64_t>(m_rng.below(2'000 * k_ms))};
            ASSERT_EQ(m_queue.arm_after(m.handle, now, delay), errc::ok);
            m = with(m, false, (now + delay).time_since_epoch().count(), 0, 0);
        }
        else if (kind < 9U)
        {
            const nanoseconds delay{static_cast<int64_t>(m_rng.below(500 * k_ms))};
            const nanoseconds period{k_ms + static_cast<int64_t>(m_rng.below(499 * k_ms))};
            ASSERT_EQ(m_queue.arm_after(m.handle, now, delay, period), errc::ok);
            m = with(m, false, (now + delay).time_since_epoch().count(), 0, period.count());
        }
        else
        {
            const realtime_time at =
                tk.realtime_now() + nanoseconds{static_cast<int64_t>(m_rng.below(2'000 * k_ms))};
            ASSERT_EQ(m_queue.arm_at_realtime(m.handle, at), errc::ok);
            m = with(m, true, 0, at.time_since_epoch().count(), 0);
        }
    }

    static timer_model with(timer_model m, bool realtime, int64_t deadline, int64_t rt_deadline,
                            int64_t period)
    {
        m.armed = true;
        m.realtime = realtime;
        m.deadline = deadline;
        m.rt_deadline = rt_deadline;
        m.period = period;
        return m;
    }

    void action()
    {
        ++c.actions;
        timer_model& m = m_models[m_rng.below(k_timers)];
        if (m.armed && m_rng.below(10) < 4U)
        {
            const auto r = m_queue.cancel(m.handle);
            ASSERT_TRUE(r.has_value());
            EXPECT_TRUE(r.value().was_pending);
            m.armed = false;
        }
        else
        {
            arm(m);
        }
        service();
        // Exponential inter-arrival, mean 5 ms.
        const auto gap = sim::round_to_i64(m_rng.exponential(5e6)) + 1;
        m_action_event = m_eng.schedule_after(nanoseconds{gap}, [this] { action(); });
    }

    sim::engine m_eng;
    sim::oscillator m_osc;
    sim::sim_clocksource m_counter;
    sim::timekeeper_driver m_drv;
    sim::sim_clockevent m_device;
    core::null_lock m_lock;
    std::vector<timers::timer_slot<Index>> m_slots;
    queue_type m_queue;
    timers::tickless_service<queue_type, timekeeping::timekeeper> m_svc;
    sim::rng m_rng;
    std::vector<timer_model> m_models;
    sim::event_id m_action_event{0};
};

template <typename Index>
class stress_timers : public ::testing::Test
{
};

using indices = ::testing::Types<timers::heap_index, timers::wheel_index, timers::list_index>;
TYPED_TEST_SUITE(stress_timers, indices);

TYPED_TEST(stress_timers, hours_of_random_arm_cancel_expire_through_tickless_glue)
{
    const uint64_t s = seed(0x5eed'7173'0001ULL);
    const int64_t hours = 6 * scale();
    harness<TypeParam> h{s};
    h.run(hours * 3600 * 1'000'000'000LL);
    const counters& c = h.c;
    this->RecordProperty("seed", std::to_string(s));
    this->RecordProperty("actions", std::to_string(c.actions));
    this->RecordProperty("fired", std::to_string(c.fired));
    this->RecordProperty("max_lateness_ns", std::to_string(c.max_lateness));
    this->RecordProperty("late_over_1ms", std::to_string(c.late_over_1ms));

    EXPECT_GT(c.actions, static_cast<uint64_t>(hours) * 700'000U);
    EXPECT_GT(c.fired, c.actions / 2U);
    EXPECT_EQ(c.unexpected, 0U);
    EXPECT_EQ(c.wrong_deadline, 0U);
    EXPECT_EQ(c.early, 0U);
    EXPECT_EQ(c.over_backstop, 0U);
    EXPECT_EQ(c.catch_up_dropped, 0U);
    EXPECT_EQ(c.lost, 0U);
    EXPECT_EQ(c.stale_periodic, 0U);
    // Lost interrupts (0.2 %) are the only cause of lateness beyond the interrupt latency.
    EXPECT_LT(c.late_over_1ms, c.fired / 100U);
}

} // namespace
} // namespace chronos::stress
