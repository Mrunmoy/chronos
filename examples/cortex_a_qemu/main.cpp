// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Cortex-A9 under qemu-system-arm -M vexpress-a9: core arithmetic, global-timer
// clocksource/clockevent, private timer, GIC PPI, timekeeper, and IRQ delivery
// via VBAR. Angel semihosting prints PASS/FAIL.
//
// Specs: DDI0407G (MPCore global/private timer, GIC map); Armv7-A ARM (VBAR,
// CPACR/FPEXC for VFP). QEMU a9gtimer: (prescaler+1)*10 ns/tick → 100 MHz.

#include "chronos/adapters/cortex_a9/cpsr_lock.hpp"
#include "chronos/adapters/cortex_a9/gic.hpp"
#include "chronos/adapters/cortex_a9/global_timer.hpp"
#include "chronos/adapters/cortex_a9/private_timer.hpp"
#include "chronos/adapters/cortex_a9/vexpress.hpp"
#include "chronos/core/detail/civil.hpp"
#include "chronos/core/time.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <atomic>
#include <cstdint>

namespace ca9 = chronos::adapters::cortex_a9;
namespace vex = chronos::adapters::cortex_a9::vexpress;

namespace
{

using chronos::core::detail::floor_div;
using chronos::core::detail::floor_mod;

void semihost_write0(const char* msg) noexcept
{
    register std::uint32_t r0 asm("r0") = 0x04U; // SYS_WRITE0
    register const char* r1 asm("r1") = msg;
    asm volatile("svc 0x00123456" : "+r"(r0), "+r"(r1) : : "memory", "cc");
}

void pause_host(uint32_t n) noexcept
{
    for (uint32_t i = 0; i < n; ++i)
    {
        semihost_write0(".");
    }
}

[[nodiscard]] bool check_floor() noexcept
{
    if (floor_div(static_cast<std::int64_t>(-5), static_cast<std::int64_t>(3)) != -2)
    {
        return false;
    }
    if (floor_mod(static_cast<std::int64_t>(-5), static_cast<std::int64_t>(3)) != 1)
    {
        return false;
    }
    const chronos::nanoseconds a{1'000'000'000};
    const chronos::nanoseconds b{250'000'000};
    return (a + b).count() == 1'250'000'000;
}

std::atomic<uint32_t> g_fires{0};
std::atomic<uint32_t> g_irq_hits{0};

struct recorder final : chronos::clockevent::clockevent_handler
{
    void on_clockevent(chronos::ticks now) noexcept override
    {
        last = now.value;
        g_fires.fetch_add(1, std::memory_order_relaxed);
    }
    uint64_t last{0};
};

ca9::global_timer_mmio g_gt{vex::k_global_timer_base, vex::k_qemu_global_timer_hz};
ca9::global_timer_clocksource<ca9::global_timer_mmio> g_cs{g_gt};
ca9::global_timer_clockevent<ca9::global_timer_mmio> g_gt_ce{g_gt};
ca9::private_timer_mmio g_pt{vex::k_private_timer_base};
ca9::private_timer_clockevent<ca9::private_timer_mmio> g_pt_ce{g_cs, g_pt};
ca9::gic_distributor_mmio g_dist{vex::k_gic_dist_base};
ca9::gic_cpu_mmio g_cpu{vex::k_gic_cpu_base};
ca9::gic_controller<ca9::gic_distributor_mmio, ca9::gic_cpu_mmio> g_gic{g_dist, g_cpu};
ca9::cpsr_irq_lock g_lock{};
chronos::timekeeping::timekeeper g_tk{g_cs, g_lock};
recorder g_rec{};

[[nodiscard]] bool wait_past(uint64_t until) noexcept
{
    for (uint32_t i = 0; i < 500U; ++i)
    {
        const uint64_t now = g_gt.counter();
        // Reading the counter advances QEMU's a9gtimer model and latches status.
        if (now >= until || g_gt.status())
        {
            return now >= until || g_gt.status();
        }
        pause_host(1);
    }
    return g_gt.counter() >= until || g_gt.status();
}

[[nodiscard]] bool check_global_timer_and_timekeeper() noexcept
{
    g_gt.set_control(0U);
    g_gt.set_control(ca9::k_gt_ctrl_timer_enable);
    const uint64_t a = g_gt.counter();
    pause_host(10);
    const uint64_t b = g_gt.counter();
    if (b <= a)
    {
        semihost_write0("\nFAIL: global timer did not advance\n");
        return false;
    }
    semihost_write0("\n  counter ok\n");

    if (g_tk.init() != chronos::errc::ok)
    {
        semihost_write0("FAIL: timekeeper init\n");
        return false;
    }
    const auto m0 = g_tk.monotonic_now();
    pause_host(10);
    g_tk.update();
    if (g_tk.monotonic_now() <= m0)
    {
        semihost_write0("FAIL: monotonic did not advance\n");
        return false;
    }
    semihost_write0("  timekeeper ok\n");

    g_fires.store(0, std::memory_order_relaxed);
    g_rec.last = 0;
    g_gt_ce.set_handler(&g_rec);
    g_gt_ce.cancel();
    const uint64_t now = g_gt.counter();
    // Far enough that compare cannot race with programming skew under QEMU.
    const uint64_t deadline = now + 100'000U;
    if (g_gt_ce.program(chronos::ticks{deadline}) != chronos::errc::ok)
    {
        semihost_write0("FAIL: global timer program\n");
        return false;
    }
    if (!wait_past(deadline + 1U))
    {
        semihost_write0("FAIL: global timer wait timeout\n");
        return false;
    }
    // Strict QEMU compare is (counter > compare); allow a few more ticks to latch status.
    for (uint32_t i = 0; i < 50U && !g_gt.status(); ++i)
    {
        (void)g_gt.counter();
        pause_host(1);
    }
    if (!g_gt.status())
    {
        semihost_write0("FAIL: global timer status timeout\n");
        return false;
    }
    g_gt_ce.on_interrupt();
    if (g_fires.load() == 0U || g_rec.last < deadline)
    {
        semihost_write0("FAIL: global timer clockevent\n");
        return false;
    }
    semihost_write0("  clockevent (poll) ok\n");
    return true;
}

[[nodiscard]] bool check_private_timer() noexcept
{
    g_fires.store(0, std::memory_order_relaxed);
    g_pt_ce.set_handler(&g_rec);
    const uint64_t now = g_gt.counter();
    const uint64_t deadline = now + 20'000U;
    if (g_pt_ce.program(chronos::ticks{deadline}) != chronos::errc::ok)
    {
        semihost_write0("FAIL: private timer program\n");
        return false;
    }
    if (!wait_past(deadline + 1U))
    {
        semihost_write0("FAIL: private timer wait timeout\n");
        return false;
    }
    for (uint32_t i = 0; i < 200U && !g_pt.status(); ++i)
    {
        // Reading Counter advances QEMU's private-timer ptimer under TCG.
        (void)g_pt.counter();
        pause_host(1);
    }
    if (!g_pt.status())
    {
        semihost_write0("FAIL: private timer status timeout\n");
        return false;
    }
    g_pt_ce.on_interrupt();
    if (g_fires.load() == 0U)
    {
        semihost_write0("FAIL: private timer clockevent\n");
        return false;
    }
    semihost_write0("  private timer ok\n");
    return true;
}

[[nodiscard]] bool check_irq_delivery() noexcept
{
    g_gic.enable();
    g_gic.enable_irq(vex::k_global_timer_ppi);

    g_fires.store(0, std::memory_order_relaxed);
    g_irq_hits.store(0, std::memory_order_relaxed);
    g_rec.last = 0;
    g_gt_ce.set_handler(&g_rec);

    const uint64_t deadline = g_gt.counter() + 100'000U;
    if (g_gt_ce.program(chronos::ticks{deadline}) != chronos::errc::ok)
    {
        semihost_write0("FAIL: irq path program\n");
        return false;
    }

    // Unmask IRQs; the VBAR IRQ stub calls chronos_a9_irq_c.
    __asm volatile("cpsie i" ::: "memory");

    for (uint32_t i = 0; i < 500U && g_irq_hits.load(std::memory_order_relaxed) == 0U; ++i)
    {
        // Advance QEMU's a9gtimer so the compare can latch and raise PPI 27.
        (void)g_gt.counter();
        pause_host(1);
    }
    __asm volatile("cpsid i" ::: "memory");

    if (g_irq_hits.load(std::memory_order_relaxed) == 0U)
    {
        semihost_write0("FAIL: IRQ not delivered\n");
        return false;
    }
    if (g_fires.load(std::memory_order_relaxed) == 0U)
    {
        semihost_write0("FAIL: IRQ handler did not fire clockevent\n");
        return false;
    }
    semihost_write0("  IRQ delivery ok\n");
    return true;
}

} // namespace

extern "C" void chronos_a9_irq_c(void)
{
    const uint32_t irq = g_gic.acknowledge();
    if (irq == vex::k_global_timer_ppi)
    {
        g_irq_hits.fetch_add(1, std::memory_order_relaxed);
        g_gt_ce.on_interrupt();
    }
    if (irq < 1020U)
    {
        g_gic.end(irq);
    }
}

extern "C" int main()
{
    if (!check_floor())
    {
        semihost_write0("CHRONOS-QEMU FAIL: core arithmetic\n");
        return 1;
    }
    if (!check_global_timer_and_timekeeper())
    {
        semihost_write0("CHRONOS-QEMU FAIL: global timer/timekeeper\n");
        return 1;
    }
    if (!check_private_timer())
    {
        semihost_write0("CHRONOS-QEMU FAIL: private timer\n");
        return 1;
    }
    if (!check_irq_delivery())
    {
        semihost_write0("CHRONOS-QEMU FAIL: IRQ\n");
        return 1;
    }
    semihost_write0("CHRONOS-QEMU PASS\n");
    return 0;
}
