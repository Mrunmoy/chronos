// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/aarch64/generic_timer.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <time.h>

#include <cstdint>
#include <vector>

namespace chronos::adapters::aarch64
{
namespace
{

struct fake_timer
{
    [[nodiscard]] uint64_t counter() const noexcept
    {
        return now;
    }
    [[nodiscard]] uint64_t frequency() const noexcept
    {
        return 62'500'000U;
    }
    void set_compare(uint64_t v) const noexcept
    {
        cval = v;
    }
    void set_control(uint64_t v) const noexcept
    {
        ctl = v;
    }
    /// Level-sensitive interrupt line as the GIC would see it.
    [[nodiscard]] bool asserted() const noexcept
    {
        return (ctl & k_ctl_enable) != 0U && (ctl & k_ctl_imask) == 0U && now >= cval;
    }
    mutable uint64_t now{1'000};
    mutable uint64_t cval{0};
    mutable uint64_t ctl{0};
};

class recorder final : public clockevent::clockevent_handler
{
public:
    void on_clockevent(ticks t) noexcept override
    {
        fired.push_back(t.value);
    }
    std::vector<uint64_t> fired;
};

TEST(generic_timer, clocksource_describes_the_counter)
{
    const fake_timer regs;
    const generic_timer_clocksource<fake_timer> cs(regs);
    EXPECT_EQ(cs.info().frequency_hz, 62'500'000U);
    EXPECT_EQ(cs.info().width_bits, 56U);
    EXPECT_EQ(cs.read(), 1'000U);
}

TEST(generic_timer, clockevent_uses_the_absolute_compare)
{
    const fake_timer regs;
    generic_timer_clockevent<fake_timer> ev(regs);
    recorder rec;
    ev.set_handler(&rec);
    ASSERT_EQ(ev.program(ticks{5'000}), errc::ok);
    EXPECT_FALSE(regs.asserted());
    regs.now = 5'000;
    ASSERT_TRUE(regs.asserted());
    ev.on_interrupt();
    EXPECT_FALSE(regs.asserted()); // masked, no interrupt storm
    ASSERT_EQ(rec.fired.size(), 1U);
    // Past deadline: the hardware condition holds immediately.
    ASSERT_EQ(ev.program(ticks{10}), errc::ok);
    EXPECT_TRUE(regs.asserted());
    ev.cancel();
    EXPECT_FALSE(regs.asserted());
    EXPECT_EQ(ev.program(ticks{regs.now + (uint64_t{1} << 56U)}), errc::out_of_range);
}

#if defined(__aarch64__)

uint64_t raw_ns()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000U) + static_cast<uint64_t>(ts.tv_nsec);
}

// Real CNTVCT_EL0 from EL0 (natively or under qemu-aarch64), cross-checked with the kernel.
TEST(generic_timer, el0_counter_runs_a_timekeeper_in_step_with_the_kernel)
{
    const el0_counter_registers regs;
    const generic_timer_clocksource<el0_counter_registers> cs(regs);
    ASSERT_GT(cs.info().frequency_hz, 0U);
    core::null_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    const uint64_t k0 = raw_ns();
    const int64_t m0 = tk.raw_monotonic_now().time_since_epoch().count();
    uint64_t last = cs.read();
    while (raw_ns() - k0 < 20'000'000U)
    {
        const uint64_t v = cs.read();
        ASSERT_GE(v, last);
        last = v;
        tk.update();
    }
    const int64_t m1 = tk.raw_monotonic_now().time_since_epoch().count();
    const auto k_elapsed = static_cast<int64_t>(raw_ns() - k0);
    // Counter and kernel clock are independent paths (under QEMU both follow the host clock).
    EXPECT_NEAR(static_cast<double>(m1 - m0), static_cast<double>(k_elapsed), 2e6);
}

#endif

} // namespace
} // namespace chronos::adapters::aarch64
