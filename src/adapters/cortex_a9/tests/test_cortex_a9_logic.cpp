// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/cortex_a9/gic.hpp"
#include "chronos/adapters/cortex_a9/global_timer.hpp"
#include "chronos/adapters/cortex_a9/private_timer.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace chronos::adapters::cortex_a9
{
namespace
{

struct fake_global_timer
{
    [[nodiscard]] uint64_t counter() const noexcept
    {
        return now;
    }
    [[nodiscard]] uint32_t frequency() const noexcept
    {
        return 100'000'000U;
    }
    void set_compare(uint64_t v) const noexcept
    {
        compare = v;
    }
    void set_control(uint32_t v) const noexcept
    {
        control = v;
    }
    void clear_status() const noexcept
    {
        status_bit = false;
    }
    [[nodiscard]] bool status() const noexcept
    {
        return status_bit;
    }
    /// Level as the GIC would see it when IRQ+Comp enabled and counter >= compare.
    [[nodiscard]] bool asserted() const noexcept
    {
        return (control & k_gt_ctrl_timer_enable) != 0U &&
               (control & k_gt_ctrl_comp_enable) != 0U &&
               (control & k_gt_ctrl_irq_enable) != 0U && now >= compare;
    }
    void step_to_deadline() const noexcept
    {
        now = compare;
        if (asserted())
        {
            status_bit = true;
        }
    }

    mutable uint64_t now{1'000};
    mutable uint64_t compare{0};
    mutable uint32_t control{0};
    mutable bool status_bit{false};
};

struct fake_private_timer
{
    void set_load(uint32_t v) noexcept
    {
        load = v;
    }
    void set_counter(uint32_t v) noexcept
    {
        counter = v;
    }
    void set_control(uint32_t v) noexcept
    {
        control = v;
    }
    void clear_status() noexcept
    {
        status_bit = false;
        soft_pending = false;
    }
    void set_pending() noexcept
    {
        soft_pending = true;
    }
    [[nodiscard]] bool status() const noexcept
    {
        return soft_pending || status_bit;
    }
    void expire() noexcept
    {
        if ((control & k_pt_ctrl_enable) != 0U)
        {
            counter = 0;
            status_bit = true;
        }
    }

    uint32_t load{0};
    uint32_t counter{0};
    uint32_t control{0};
    bool status_bit{false};
    bool soft_pending{false};
};

struct fake_dist
{
    void write_ctlr(uint32_t v) noexcept
    {
        ctlr = v;
    }
    void write_isenabler(uint32_t index, uint32_t bits) noexcept
    {
        isenabler[index] |= bits;
    }
    void write_icenabler(uint32_t index, uint32_t bits) noexcept
    {
        isenabler[index] &= ~bits;
    }
    void write_icpendr(uint32_t index, uint32_t bits) noexcept
    {
        ispendr[index] &= ~bits;
    }
    [[nodiscard]] uint32_t read_ispendr(uint32_t index) const noexcept
    {
        return ispendr[index];
    }
    void write_ipriority(uint32_t irq, uint8_t pri) noexcept
    {
        priority[irq] = pri;
    }
    void write_itargets(uint32_t irq, uint8_t targets) noexcept
    {
        target[irq] = targets;
    }
    void raise(uint32_t irq) noexcept
    {
        ispendr[irq / 32U] |= (1U << (irq % 32U));
    }

    uint32_t ctlr{0};
    uint32_t isenabler[4]{};
    uint32_t ispendr[4]{};
    uint8_t priority[64]{};
    uint8_t target[64]{};
};

struct fake_cpu
{
    void write_ctlr(uint32_t v) noexcept
    {
        ctlr = v;
    }
    void write_pmr(uint32_t v) noexcept
    {
        pmr = v;
    }
    [[nodiscard]] uint32_t read_iar() const noexcept
    {
        return hppir;
    }
    void write_eoir(uint32_t) const noexcept {}
    [[nodiscard]] uint32_t read_hppir() const noexcept
    {
        return hppir;
    }
    uint32_t ctlr{0};
    uint32_t pmr{0};
    uint32_t hppir{1023U};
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

class null_lock final : public core::lock_interface
{
public:
    void lock() noexcept override {}
    void unlock() noexcept override {}
};

TEST(cortex_a9_global_timer, clocksource_describes_the_counter)
{
    const fake_global_timer regs;
    const global_timer_clocksource<fake_global_timer> cs(regs);
    EXPECT_EQ(cs.info().frequency_hz, 100'000'000U);
    EXPECT_EQ(cs.info().width_bits, 64U);
    EXPECT_EQ(cs.read(), 1'000U);
}

TEST(cortex_a9_global_timer, clockevent_absolute_compare)
{
    fake_global_timer regs;
    global_timer_clockevent<fake_global_timer> ev(regs);
    recorder rec;
    ev.set_handler(&rec);
    ASSERT_EQ(ev.program(ticks{5'000}), errc::ok);
    EXPECT_FALSE(regs.asserted());
    regs.step_to_deadline();
    ASSERT_TRUE(regs.asserted());
    EXPECT_TRUE(ev.status_asserted());
    ev.on_interrupt();
    ASSERT_EQ(rec.fired.size(), 1U);
    EXPECT_GE(rec.fired[0], 5'000U);
    // Past deadline asserts immediately.
    regs.now = 10'000;
    ASSERT_EQ(ev.program(ticks{10}), errc::ok);
    regs.step_to_deadline();
    EXPECT_TRUE(regs.asserted());
    ev.cancel();
    EXPECT_EQ(regs.control & k_gt_ctrl_comp_enable, 0U);
}

TEST(cortex_a9_global_timer, drives_a_timekeeper)
{
    fake_global_timer regs;
    global_timer_clocksource<fake_global_timer> cs(regs);
    null_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    const auto m0 = tk.monotonic_now();
    regs.now += 100'000'000U; // 1 s
    tk.update();
    EXPECT_GT(tk.monotonic_now(), m0);
}

TEST(cortex_a9_private_timer, relative_oneshot_and_soft_trigger)
{
    fake_global_timer gt;
    global_timer_clocksource<fake_global_timer> cs(gt);
    fake_private_timer pt;
    private_timer_clockevent<fake_private_timer> ev(cs, pt);
    recorder rec;
    ev.set_handler(&rec);

    ASSERT_EQ(ev.program(ticks{gt.now + 500}), errc::ok);
    EXPECT_EQ(pt.load, 500U);
    EXPECT_TRUE(ev.armed());
    pt.expire();
    EXPECT_TRUE(ev.status_asserted());
    gt.now += 500;
    ev.on_interrupt();
    ASSERT_EQ(rec.fired.size(), 1U);

    // Past deadline soft-triggers.
    ASSERT_EQ(ev.program(ticks{gt.now - 1}), errc::ok);
    EXPECT_TRUE(pt.soft_pending);
    ev.on_interrupt();
    EXPECT_EQ(rec.fired.size(), 2U);
}

TEST(cortex_a9_gic, enables_ppi_and_reports_pending)
{
    fake_dist dist;
    fake_cpu cpu;
    gic_controller<fake_dist, fake_cpu> gic(dist, cpu);
    gic.enable();
    EXPECT_EQ(dist.ctlr, k_gic_ctlr_enable);
    EXPECT_EQ(cpu.ctlr, k_gic_ctlr_enable);
    EXPECT_EQ(cpu.pmr, 0xFFU);

    gic.enable_irq(27U);
    EXPECT_NE(dist.isenabler[0] & (1U << 27U), 0U);
    EXPECT_EQ(dist.priority[27], 0xA0U);

    dist.raise(27U);
    EXPECT_TRUE(gic.irq_pending(27U));
    cpu.hppir = 27U;
    EXPECT_EQ(gic.highest_pending(), 27U);
}

} // namespace
} // namespace chronos::adapters::cortex_a9
