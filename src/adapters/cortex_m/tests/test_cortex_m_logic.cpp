// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Host tests of the Cortex-M adapter logic against simulated registers. The same code runs on
// emulated cores in the QEMU firmware (board/mps2).

#include "chronos/adapters/cortex_m/compare_clockevent.hpp"
#include "chronos/adapters/cortex_m/dwt_clocksource.hpp"
#include "chronos/adapters/cortex_m/systick.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

namespace chronos::adapters::cortex_m
{
namespace
{

/// SysTick model: absolute tick time t; VAL = LOAD - (t mod (LOAD+1)); PENDSTSET set on each
/// wrap and cleared when the test "takes" the exception. Optionally advances time on every
/// register read to exercise read/wrap interleavings.
class fake_systick
{
public:
    explicit fake_systick(uint32_t load)
        : m_load(load)
    {
    }

    [[nodiscard]] uint32_t reload() const noexcept
    {
        return m_load;
    }
    [[nodiscard]] uint32_t current() const noexcept
    {
        step();
        return m_load - static_cast<uint32_t>(m_t % (uint64_t{m_load} + 1U));
    }
    [[nodiscard]] bool wrap_pending() const noexcept
    {
        step();
        return m_pending;
    }

    void advance(uint64_t ticks) const noexcept
    {
        const uint64_t period = uint64_t{m_load} + 1U;
        const uint64_t before = m_t / period;
        m_t += ticks;
        if (m_t / period != before)
        {
            m_unserviced += m_t / period - before;
            m_pending = true;
        }
    }

    /// Take the SysTick exception: hardware clears PENDSTSET on entry.
    template <typename Hook>
    void service(Hook&& hook) const
    {
        while (m_unserviced > 0U)
        {
            m_pending = false;
            --m_unserviced;
            hook();
        }
    }

    mutable uint64_t step_per_read{0};
    [[nodiscard]] uint64_t now() const noexcept
    {
        return m_t;
    }

private:
    void step() const noexcept
    {
        if (step_per_read != 0U)
        {
            advance(step_per_read);
        }
    }

    uint32_t m_load;
    mutable uint64_t m_t{0};
    mutable uint64_t m_unserviced{0};
    mutable bool m_pending{false};
};

TEST(systick_clocksource, extends_an_arbitrary_reload_exactly)
{
    const fake_systick regs(24'999U); // 1 kHz tick at 25 MHz
    systick_clocksource<fake_systick> cs(regs, 25'000'000U);
    cs.start();
    EXPECT_EQ(cs.reload(), 24'999U);
    std::mt19937_64 rng(7);
    for (int i = 0; i < 200'000; ++i)
    {
        regs.advance(rng() % 12'000U); // the exception may lag a wrap by under half a period
        // The extension is exact whether or not the exception has been taken yet.
        ASSERT_EQ(cs.read(), regs.now()) << i;
        if ((rng() % 2U) == 0U)
        {
            regs.service([&] { cs.on_systick(); });
            ASSERT_EQ(cs.read(), regs.now()) << i;
        }
        else
        {
            regs.service([&] { cs.on_systick(); });
        }
    }
}

TEST(systick_clocksource, never_decreases_when_the_counter_moves_during_a_read)
{
    const fake_systick regs(999U);
    systick_clocksource<fake_systick> cs(regs, 1'000'000U);
    cs.start();
    uint64_t last = 0;
    for (uint64_t step = 1; step < 400; step += 3)
    {
        regs.step_per_read = step;
        for (int i = 0; i < 2'000; ++i)
        {
            const uint64_t v = cs.read();
            ASSERT_GE(v, last);
            ASSERT_LE(v, regs.now());
            last = v;
            regs.service([&] { cs.on_systick(); });
        }
    }
}

TEST(systick_overflow_hw, feeds_the_overflow_extender)
{
    const fake_systick regs(k_systick_max_reload);
    const systick_overflow_hw<fake_systick> hw(regs);
    clocksource::overflow_extender ext(hw, 24U);
    clocksource::clocksource_info info;
    info.frequency_hz = 25'000'000U;
    info.width_bits = 56U;
    const overflow_extended_clocksource cs(ext, info);
    std::mt19937_64 rng(3);
    for (int i = 0; i < 100'000; ++i)
    {
        regs.advance(rng() % (uint64_t{1} << 23U));
        ASSERT_EQ(cs.read(), regs.now());
        regs.service([&] { ext.on_overflow(); });
        ASSERT_EQ(cs.read(), regs.now());
    }
}

TEST(systick_clocksource, runs_a_timekeeper)
{
    const fake_systick regs(24'999U);
    systick_clocksource<fake_systick> cs(regs, 25'000'000U);
    cs.start();
    core::null_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    for (int ms = 1; ms <= 5'000; ++ms)
    {
        regs.advance(25'000U);
        regs.service([&] {
            cs.on_systick();
            tk.update();
        });
        ASSERT_EQ(tk.raw_monotonic_now().time_since_epoch(), milliseconds{ms});
    }
}

struct fake_cycles
{
    [[nodiscard]] uint32_t cycles() const noexcept
    {
        return value;
    }
    uint32_t value{0};
};

TEST(dwt_clocksource, is_a_32_bit_counter_for_the_timekeeper)
{
    fake_cycles regs;
    const dwt_clocksource<fake_cycles> cs(regs, 480'000'000U);
    EXPECT_EQ(cs.info().width_bits, 32U);
    EXPECT_LT(cs.info().max_observation_interval(), seconds{9});
    core::null_lock lock;
    timekeeping::timekeeper_config cfg;
    cfg.max_update_interval = seconds{1};
    timekeeping::timekeeper tk(cs, lock, cfg);
    ASSERT_EQ(tk.init(), errc::ok);
    for (int i = 0; i < 100; ++i) // 100 x 0.5 s: crosses several 32-bit wraps
    {
        regs.value += 240'000'000U;
        tk.update();
    }
    EXPECT_EQ(tk.raw_monotonic_now().time_since_epoch(), seconds{50});
}

// ── compare clockevent ──────────────────────────────────────────

class stepping_source final : public clocksource::clocksource
{
public:
    stepping_source()
    {
        m_info.frequency_hz = 1'000'000U;
    }
    [[nodiscard]] uint64_t read() const noexcept override
    {
        t += step_per_read;
        return t;
    }
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }
    mutable uint64_t t{1000};
    uint64_t step_per_read{0};

private:
    ::chronos::clocksource::clocksource_info m_info{};
};

class fake_compare final : public compare_timer
{
public:
    void arm(uint64_t deadline, uint64_t now) noexcept override
    {
        armed = true;
        armed_deadline = deadline;
        armed_now = now;
        ++arms;
    }
    void disarm() noexcept override
    {
        armed = false;
        pending = false;
    }
    void trigger() noexcept override
    {
        pending = true;
    }
    void acknowledge() noexcept override
    {
        pending = false;
        armed = false;
        ++acks;
    }
    [[nodiscard]] uint64_t max_delta_ticks() const noexcept override
    {
        return 0xFFFF'FFFFU;
    }
    bool armed{false};
    bool pending{false};
    uint64_t armed_deadline{0};
    uint64_t armed_now{0};
    int arms{0};
    int acks{0};
};

class counting_lock final : public core::lock_interface
{
public:
    void lock() noexcept override
    {
        ++depth;
        ++locks;
    }
    void unlock() noexcept override
    {
        --depth;
    }
    int depth{0};
    int locks{0};
};

class recorder final : public clockevent::clockevent_handler
{
public:
    void on_clockevent(ticks now) noexcept override
    {
        fired.push_back(now.value);
    }
    std::vector<uint64_t> fired;
};

struct compare_fixture : ::testing::Test
{
    stepping_source src;
    fake_compare hw;
    counting_lock lock;
    compare_clockevent dev{src, hw, lock};
    recorder rec;
    void SetUp() override
    {
        dev.set_handler(&rec);
    }
};

TEST_F(compare_fixture, arms_the_binding_and_fires_at_the_deadline)
{
    ASSERT_EQ(dev.program(ticks{5000}), errc::ok);
    EXPECT_TRUE(hw.armed);
    EXPECT_EQ(hw.armed_deadline, 5000U);
    EXPECT_GT(lock.locks, 0);
    EXPECT_EQ(lock.depth, 0);
    src.t = 5000;
    dev.on_interrupt();
    ASSERT_EQ(rec.fired.size(), 1U);
    EXPECT_EQ(rec.fired[0], 5000U);
    EXPECT_FALSE(dev.armed());
}

TEST_F(compare_fixture, early_interrupt_rearms_instead_of_firing)
{
    ASSERT_EQ(dev.program(ticks{5000}), errc::ok);
    src.t = 4990; // e.g. a relative timer clocked slightly fast
    dev.on_interrupt();
    EXPECT_TRUE(rec.fired.empty());
    EXPECT_EQ(dev.early_interrupts(), 1U);
    EXPECT_TRUE(hw.armed);
    EXPECT_EQ(hw.armed_now, 4990U);
    src.t = 5001;
    dev.on_interrupt();
    ASSERT_EQ(rec.fired.size(), 1U);
}

TEST_F(compare_fixture, past_deadline_is_triggered_in_software)
{
    ASSERT_EQ(dev.program(ticks{10}), errc::ok);
    EXPECT_TRUE(hw.pending);
    EXPECT_FALSE(hw.armed);
    dev.on_interrupt();
    EXPECT_EQ(rec.fired.size(), 1U);
}

TEST_F(compare_fixture, deadline_passing_while_programming_is_triggered)
{
    src.step_per_read = 50;
    ASSERT_EQ(dev.program(ticks{src.t + 60}), errc::ok);
    EXPECT_TRUE(hw.pending);
}

TEST_F(compare_fixture, cancel_and_handler_removal)
{
    ASSERT_EQ(dev.program(ticks{5000}), errc::ok);
    dev.cancel();
    EXPECT_FALSE(hw.armed);
    src.t = 6000;
    dev.on_interrupt(); // stale interrupt after cancel
    EXPECT_TRUE(rec.fired.empty());
    ASSERT_EQ(dev.program(ticks{0}), errc::ok);
    dev.set_handler(nullptr);
    dev.on_interrupt();
    EXPECT_TRUE(rec.fired.empty());
    EXPECT_EQ(dev.fires(), 1U);
}

TEST_F(compare_fixture, rejects_deadlines_beyond_the_binding_range)
{
    EXPECT_EQ(dev.program(ticks{src.t + 0x1'0000'0000U}), errc::out_of_range);
    EXPECT_EQ(dev.info().max_delta_ticks, 0xFFFF'FFFFU);
    EXPECT_EQ(dev.info().source_frequency_hz, 1'000'000U);
}

} // namespace
} // namespace chronos::adapters::cortex_m
