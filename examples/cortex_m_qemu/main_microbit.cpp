// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Armv6-M (Cortex-M0) validation firmware for QEMU -M microbit.
//
// Armv6-M has no LDREX/STREX and no 64-bit atomics. This runs the real timekeeper (whose
// core::seqlock publishes state with plain 32-bit loads/stores and barriers) on SysTick, with
// the writer (timekeeper::update) in the SysTick exception under a PRIMASK lock and readers in
// thread mode that the writer preempts continuously. Any LDREX/STREX in the image would fault
// (UsageFault -> HardFault on Armv6-M), which the startup code reports as FAIL.

#include "chronos/adapters/cortex_m/critical_section.hpp"
#include "chronos/adapters/cortex_m/mmio.hpp"
#include "chronos/adapters/cortex_m/systick.hpp"
#include "chronos/board/microbit/board.hpp"
#include "chronos/clocksource/counter_extender.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <atomic>
#include <cstdint>

namespace cm = chronos::adapters::cortex_m;
namespace board = chronos::board::microbit;
using chronos::errc;

namespace
{

const cm::systick_mmio g_regs;
cm::systick_clocksource<cm::systick_mmio> g_cs_tick(g_regs, board::k_cpu_hz);
const cm::systick_overflow_hw<cm::systick_mmio> g_overflow_hw(g_regs);
chronos::clocksource::overflow_extender g_extender(g_overflow_hw, 24U);
cm::primask_lock g_lock;

std::atomic<chronos::timekeeping::timekeeper*> g_tk{nullptr};
std::atomic<uint32_t> g_isr_updates{0};
volatile int g_mode = 0;

bool check(bool ok, const char* what)
{
    board::uart_write(ok ? "  ok   " : "  FAIL ");
    board::uart_write(what);
    board::uart_write("\n");
    return ok;
}

void field(const char* name, int64_t value)
{
    board::uart_write("  ");
    board::uart_write(name);
    board::uart_write("=");
    board::uart_write_i64(value);
    board::uart_write("\n");
}

bool run_phase(const char* name, const chronos::clocksource::clocksource& cs, int64_t duration_ms)
{
    board::uart_write("phase ");
    board::uart_write(name);
    board::uart_write("\n");
    chronos::timekeeping::timekeeper_config cfg;
    cfg.max_update_interval = chronos::seconds{2}; // a 2^24 SysTick period is 1.05 s at 16 MHz
    chronos::timekeeping::timekeeper tk(cs, g_lock, cfg);
    bool ok = check(tk.init() == errc::ok, "timekeeper init");
    g_isr_updates.store(0, std::memory_order_relaxed);
    g_tk.store(&tk, std::memory_order_release);

    const uint32_t ref0 = board::reference_count();
    const int64_t mono0 = tk.monotonic_now().time_since_epoch().count();

    int64_t last = mono0;
    int64_t mono = mono0;
    int64_t max_dev = 0;
    uint32_t reads = 0;
    uint32_t backwards = 0;
    while (mono - mono0 < duration_ms * 1'000'000)
    {
        const uint32_t r_before = board::reference_count();
        mono = tk.monotonic_now().time_since_epoch().count();
        const uint32_t r_after = board::reference_count();
        ++reads;
        backwards += (mono < last) ? 1U : 0U;
        last = mono;
        // 62.5 ns per 16 MHz reference tick.
        const int64_t lo = (static_cast<int64_t>(r_before - ref0) * 125) / 2;
        const int64_t hi = (static_cast<int64_t>(r_after - ref0) * 125 + 1) / 2;
        const int64_t elapsed = mono - mono0;
        const int64_t dev = (elapsed < lo) ? lo - elapsed : (elapsed > hi ? elapsed - hi : 0);
        max_dev = (dev > max_dev) ? dev : max_dev;
    }
    g_tk.store(nullptr, std::memory_order_release);
    const uint32_t ref_end = board::reference_count();
    field("reference_elapsed_ns", (static_cast<int64_t>(ref_end - ref0) * 125) / 2);

    field("reads", reads);

    field("isr_updates", g_isr_updates.load());
    field("elapsed_ns", last - mono0);
    field("max_dev_from_reference_ns", max_dev);
    ok &= check(backwards == 0U, "monotonic never decreased under ISR writers");
    // QEMU's nRF51 TIMER model gains on SysTick by 70-170 ppm depending on how often it is
    // captured (an emulator artefact: under -icount both derive from the same virtual clock, and
    // the mps2 CMSDK reference agrees exactly), so the bound here is looser than on mps2.
    ok &= check(max_dev <= 10'000 + (duration_ms * 1'000'000) / 4'000,
                "agrees with the TIMER0 reference within 10 us + 250 ppm");
    ok &= check(g_isr_updates.load() > 0U, "writer ran in the SysTick exception");
    ok &= check(tk.stats().late_updates == 0U, "no late updates");
    return ok;
}

} // namespace

extern "C" void SysTick_Handler()
{
    if (g_mode == 1)
    {
        g_extender.on_overflow();
    }
    else if (g_mode == 2)
    {
        g_cs_tick.on_systick();
    }
    if (chronos::timekeeping::timekeeper* tk = g_tk.load(std::memory_order_acquire))
    {
        tk->update();
        g_isr_updates.store(g_isr_updates.load(std::memory_order_relaxed) + 1U, std::memory_order_relaxed);
    }
}

int main()
{
    board::uart_write("CHRONOS-QEMU armv6-m (cortex-m0) timekeeping firmware\n");
    board::reference_start();

    chronos::clocksource::clocksource_info info;
    info.frequency_hz = board::k_cpu_hz;
    info.width_bits = 56U;
    info.flags = chronos::clocksource::clocksource_flags::per_cpu;
    const cm::overflow_extended_clocksource cs_wide(g_extender, info);

    bool ok = true;
    g_mode = 1;
    g_regs.configure(cm::k_systick_max_reload);
    ok &= run_phase("A: systick 2^24 + overflow_extender", cs_wide, 2'500);

    g_mode = 0;
    g_regs.configure(15'999U); // 1 kHz
    g_cs_tick.start();
    g_mode = 2;
    ok &= run_phase("B: systick 1 kHz + systick_clocksource", g_cs_tick, 1'000);

    board::uart_write(ok ? "CHRONOS-QEMU PASS\n" : "CHRONOS-QEMU FAIL\n");
    return ok ? 0 : 1;
}
