// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Bare-metal validation firmware for QEMU mps2-an385/an386/an500.
//
// Runs the real Chronos timekeeper on SysTick in two configurations:
//   A. LOAD = 0xFFFFFF, extended by clocksource::overflow_extender (PRIMASK writer lock);
//   B. LOAD = 24999 (1 kHz RTOS-style tick), extended by systick_clocksource (BASEPRI writer
//      lock on Armv7-M, PRIMASK on Armv6-M).
// A CMSDK timer drives timekeeper::update() through compare_clockevent every 10 ms from its
// ISR (priority below SysTick) while thread mode reads the clocks continuously. A second CMSDK
// timer, free-running and independent of SysTick, is the reference. Results go to UART0; the
// exit status goes to QEMU through semihosting.

#include "chronos/adapters/cortex_m/cmsdk_timer.hpp"
#include "chronos/adapters/cortex_m/compare_clockevent.hpp"
#include "chronos/adapters/cortex_m/critical_section.hpp"
#include "chronos/adapters/cortex_m/mmio.hpp"
#include "chronos/adapters/cortex_m/systick.hpp"
#include "chronos/board/mps2/board.hpp"
#include "chronos/clocksource/counter_extender.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <atomic>
#include <cstdint>

namespace cm = chronos::adapters::cortex_m;
namespace board = chronos::board::mps2;
using chronos::errc;
using chronos::milliseconds;

namespace
{

constexpr uint8_t k_systick_priority = 0x40U;
constexpr uint8_t k_timer_priority = 0x80U;
constexpr int64_t k_update_period_ms = 10;

const cm::systick_mmio g_systick_regs;

// Configuration A
const cm::systick_overflow_hw<cm::systick_mmio> g_overflow_hw(g_systick_regs);
chronos::clocksource::overflow_extender g_extender(g_overflow_hw, 24U);
constexpr chronos::clocksource::clocksource_info extended_info()
{
    chronos::clocksource::clocksource_info i;
    i.frequency_hz = board::k_sysclk_hz;
    i.width_bits = 56U;
    i.direction = chronos::clocksource::count_direction::down;
    i.flags = chronos::clocksource::clocksource_flags::per_cpu;
    return i;
}
const cm::overflow_extended_clocksource g_cs_a(g_extender, extended_info());

// Configuration B
cm::systick_clocksource<cm::systick_mmio> g_cs_b(g_systick_regs, board::k_sysclk_hz);

cm::primask_lock g_primask;
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__)
cm::basepri_lock<k_timer_priority> g_basepri;
constexpr const char* k_lock_b = "basepri";
#else
cm::primask_lock& g_basepri = g_primask;
constexpr const char* k_lock_b = "primask";
#endif

cm::cmsdk_timer g_timer0(board::k_timer0_base, board::k_timer0_irq);
const board::free_running_timer g_reference(board::k_timer1_base);

volatile int g_mode = 0; // 0: none, 1: A, 2: B
cm::compare_clockevent* volatile g_active_event = nullptr;

class periodic_update final : public chronos::clockevent::clockevent_handler
{
public:
    periodic_update(chronos::timekeeping::timekeeper& tk, cm::compare_clockevent& ev) noexcept
        : m_tk(tk)
        , m_ev(ev)
    {
    }

    void on_clockevent(chronos::ticks) noexcept override
    {
        m_tk.update();
        updates.store(updates.load(std::memory_order_relaxed) + 1U, std::memory_order_relaxed);
        const auto next = m_tk.ticks_for(m_tk.monotonic_now() + milliseconds{k_update_period_ms});
        if (m_ev.program(next.value) != errc::ok)
        {
            program_errors.store(program_errors.load(std::memory_order_relaxed) + 1U, std::memory_order_relaxed);
        }
    }

    // Written by the timer ISR, read by thread mode.
    std::atomic<uint32_t> updates{0};
    std::atomic<uint32_t> program_errors{0};

private:
    chronos::timekeeping::timekeeper& m_tk;
    cm::compare_clockevent& m_ev;
};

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

/// Run one configuration for @p duration_ms of Chronos monotonic time.
bool run_phase(const char* name, const chronos::clocksource::clocksource& cs,
               chronos::core::lock_interface& lock, int64_t duration_ms)
{
    board::uart_write("phase ");
    board::uart_write(name);
    board::uart_write("\n");

    chronos::timekeeping::timekeeper tk(cs, lock);
    if (!check(tk.init() == errc::ok, "timekeeper init"))
    {
        return false;
    }
    cm::compare_clockevent ev(cs, g_timer0, lock);
    periodic_update upd(tk, ev);
    ev.set_handler(&upd);
    g_active_event = &ev;

    const int64_t mono0 = tk.monotonic_now().time_since_epoch().count();
    const uint32_t ref0 = g_reference.count();
    bool ok = check(ev.program(tk.ticks_for(tk.monotonic_now() + milliseconds{k_update_period_ms}).value) == errc::ok,
                    "first clockevent programmed");

    int64_t last = mono0;
    uint64_t reads = 0;
    uint64_t backwards = 0;
    int64_t max_dev = 0;
    int64_t mono = mono0;
    while (mono - mono0 < duration_ms * 1'000'000)
    {
        // Bracket a Chronos read between two reference reads (40 ns per reference tick).
        const uint32_t r_before = g_reference.count();
        mono = tk.monotonic_now().time_since_epoch().count();
        const uint32_t r_after = g_reference.count();
        ++reads;
        if (mono < last)
        {
            ++backwards;
        }
        last = mono;
        const int64_t lo = static_cast<int64_t>(r_before - ref0) * 40;
        const int64_t hi = static_cast<int64_t>(r_after - ref0) * 40;
        const int64_t elapsed = mono - mono0;
        // Deviation outside the reference bracket (0 when inside).
        const int64_t dev = (elapsed < lo) ? lo - elapsed : (elapsed > hi ? elapsed - hi : 0);
        if (dev > max_dev)
        {
            max_dev = dev;
        }
    }
    ev.cancel();
    g_active_event = nullptr;
    ev.set_handler(nullptr);

    const auto st = tk.stats();
    field("reads", static_cast<int64_t>(reads));
    field("updates", upd.updates.load());
    field("early_interrupts", ev.early_interrupts());
    field("elapsed_ns", last - mono0);
    field("max_dev_from_reference_ns", max_dev);
    field("late_updates", static_cast<int64_t>(st.late_updates));
    ok &= check(backwards == 0U, "monotonic never decreased");
    // Both counters are clocked at 25 MHz; allow two reference ticks plus read skew.
    ok &= check(max_dev <= 2'000, "agrees with the independent CMSDK reference within 2 us");
    ok &= check(upd.updates.load() >= static_cast<uint32_t>(duration_ms / k_update_period_ms) - 2U,
                "clockevent ISR drove periodic updates");
    ok &= check(upd.program_errors.load() == 0U, "re-programming from the ISR succeeded");
    ok &= check(st.late_updates == 0U, "no update exceeded max_update_interval");
    const auto try_read = tk.try_now(chronos::clock_id::monotonic, 4);
    ok &= check(try_read.has_value(), "bounded try_now read succeeds in thread mode");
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
        g_cs_b.on_systick();
    }
}

extern "C" void TIMER0_IRQHandler()
{
    if (cm::compare_clockevent* ev = g_active_event)
    {
        ev->on_interrupt();
    }
    else
    {
        g_timer0.acknowledge();
    }
}

int main()
{
    board::uart_write("CHRONOS-QEMU cortex-m timekeeping firmware\n");
    g_reference.start();
    cm::set_systick_priority(k_systick_priority);
    g_timer0.init(k_timer_priority);

    bool ok = true;

    g_mode = 1;
    g_systick_regs.configure(cm::k_systick_max_reload);
    ok &= run_phase("A: systick 2^24 + overflow_extender, primask lock", g_cs_a, g_primask, 1'500);

    g_mode = 0;
    g_systick_regs.configure(24'999U);
    g_cs_b.start();
    g_mode = 2;
    board::uart_write("phase B lock: ");
    board::uart_write(k_lock_b);
    board::uart_write("\n");
    ok &= run_phase("B: systick 1 kHz reload + systick_clocksource", g_cs_b, g_basepri, 1'000);

#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__)
    // DWT CYCCNT: QEMU does not model it; report what the emulator does rather than assume.
    const cm::dwt_mmio dwt;
    const bool has_cyccnt = dwt.enable();
    const uint32_t c0 = dwt.cycles();
    for (int i = 0; i < 1000; ++i)
    {
        __asm volatile("nop");
    }
    const uint32_t c1 = dwt.cycles();
    board::uart_write((has_cyccnt && c1 != c0) ? "dwt: CYCCNT advancing\n"
                                               : "dwt: CYCCNT not emulated here (skipped)\n");
#endif

    board::uart_write(ok ? "CHRONOS-QEMU PASS\n" : "CHRONOS-QEMU FAIL\n");
    return ok ? 0 : 1;
}
