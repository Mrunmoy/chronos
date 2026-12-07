// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "board/board.hpp"
#include "board/board_c.h"

#include "chronos/board/mps2/registers.hpp"

#include "chronos/clockevent/clockevent.hpp"
#include "chronos/clocksource/clocksource.hpp"
#include "chronos/compat/registry.hpp"
#include "chronos/compat/timekeeper_clock.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <cstdint>

extern "C"
{
extern uint32_t __stack_bottom__[]; // NOLINT(bugprone-reserved-identifier): linker symbols
extern uint32_t __stack_top__[];    // NOLINT(bugprone-reserved-identifier)
// Board hooks called by the kit's startup.c (or, for picolibc, picolibc_support.cpp); defining
// them here keeps the kit's semihosting defaults out of these images.
void chronos_board_init();
[[noreturn]] void chronos_board_exit(int code);
[[noreturn]] void chronos_board_fault();
void SysTick_Handler();
void TIMER0_IRQHandler();
void TIMER1_IRQHandler();
uint32_t board_sbrk_calls();
}

namespace board
{
namespace mps2 = ::chronos::board::mps2;

namespace
{

using namespace chronos;
namespace cs = ::chronos::clocksource;
namespace ce = ::chronos::clockevent;

constexpr uint32_t k_stack_paint = 0xC5C5C5C5U;
constexpr uint32_t k_update_hz = 10U;

// ── interrupt masking ───────────────────────────────────────────

[[nodiscard]] uint32_t irq_save() noexcept
{
    uint32_t primask = 0;
    asm volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask)::"memory");
    return primask;
}

void irq_restore(uint32_t primask) noexcept
{
    asm volatile("msr primask, %0" ::"r"(primask) : "memory");
}

// Writers (SysTick ISR update() and thread-mode controls) are serialised by masking
// interrupts; single core, so no nesting is possible while the mask is held.
class irq_lock final : public core::lock_interface
{
public:
    void lock() noexcept override
    {
        const uint32_t saved = irq_save();
        m_saved = saved;
    }
    void unlock() noexcept override
    {
        irq_restore(m_saved);
    }

private:
    uint32_t m_saved{0};
};

// ── clocksource: CMSDK TIMER0, free-running ─────────────────────

class timer0_clocksource final : public cs::clocksource
{
public:
    timer0_clocksource() noexcept
    {
        m_info.frequency_hz = mps2::k_sysclk_hz;
        m_info.width_bits = 32;
        m_info.direction = cs::count_direction::down;
        m_info.flags = cs::clocksource_flags::stable;
        m_info.frequency_tolerance_ppm = 100;
    }

    void start() noexcept
    {
        mps2::cmsdk_timer& t = mps2::timer0();
        t.ctrl = 0U;
        t.reload = 0xFFFFFFFFU;
        t.value = 0xFFFFFFFFU;
        t.ctrl = mps2::k_timer_enable;
    }

    [[nodiscard]] uint64_t read() const noexcept override
    {
        return static_cast<uint64_t>(~mps2::timer0().value);
    }

    [[nodiscard]] const cs::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    cs::clocksource_info m_info{};
};

// ── clockevent: CMSDK TIMER1, one-shot in TIMER0 ticks ──────────

class timer1_clockevent final : public clockevent::clockevent_device
{
public:
    explicit timer1_clockevent(const timer0_clocksource& source) noexcept
        : m_source(source)
    {
        m_info.source_frequency_hz = mps2::k_sysclk_hz;
        m_info.features = clockevent::clockevent_features::oneshot;
        m_info.min_delta_ticks = 1;
        m_info.max_delta_ticks = 0x7FFFFFFFU;
    }

    [[nodiscard]] const clockevent::clockevent_info& info() const noexcept override
    {
        return m_info;
    }

    void set_handler(clockevent::clockevent_handler* handler) noexcept override
    {
        const uint32_t saved = irq_save();
        m_handler = handler;
        irq_restore(saved);
    }

    [[nodiscard]] errc program(ticks deadline) noexcept override
    {
        uint32_t delta = static_cast<uint32_t>(deadline.value - m_source.read());
        if (delta == 0U || delta > m_info.max_delta_ticks)
        {
            delta = 1U; // already due: fire as soon as possible, never drop it
        }
        mps2::cmsdk_timer& t = mps2::timer1();
        t.ctrl = 0U;
        t.intstatus = 1U;
        t.reload = delta;
        t.value = delta;
        t.ctrl = mps2::k_timer_enable | mps2::k_timer_irq_enable;
        return errc::ok;
    }

    void cancel() noexcept override
    {
        mps2::cmsdk_timer& t = mps2::timer1();
        t.ctrl = 0U;
        t.intstatus = 1U;
    }

    void on_irq() noexcept
    {
        cancel();
        m_irqs = m_irqs + 1U;
        if (m_handler != nullptr)
        {
            m_handler->on_clockevent(ticks{m_source.read()});
        }
    }

    [[nodiscard]] uint32_t irqs() const noexcept
    {
        return m_irqs;
    }

private:
    const timer0_clocksource& m_source;
    clockevent::clockevent_info m_info{};
    clockevent::clockevent_handler* m_handler{nullptr};
    volatile uint32_t m_irqs{0};
};

// ── wait environment: sleep the core until a monotonic deadline ──

class wfi_wait final : public compat::wait_environment
{
public:
    wfi_wait(const timekeeping::timekeeper& tk, timer1_clockevent& alarm) noexcept
        : m_tk(tk)
        , m_alarm(alarm)
    {
    }

    [[nodiscard]] errc wait_until(monotonic_time deadline) noexcept override
    {
        uint32_t ipsr = 0;
        asm volatile("mrs %0, ipsr" : "=r"(ipsr));
        if (ipsr != 0U)
        {
            return errc::not_supported; // interrupt handlers cannot block
        }
        for (;;)
        {
            // Check and arm with interrupts masked; WFI still wakes on a pending interrupt,
            // which is taken as soon as the mask is lifted.
            const uint32_t saved = irq_save();
            if (m_tk.monotonic_now() >= deadline)
            {
                irq_restore(saved);
                return errc::ok;
            }
            const timekeeping::tick_deadline when = m_tk.ticks_for(deadline);
            const errc armed = m_alarm.program(when.value);
            if (armed == errc::ok)
            {
                asm volatile("wfi" ::: "memory");
            }
            irq_restore(saved);
        }
    }

private:
    const timekeeping::timekeeper& m_tk;
    timer1_clockevent& m_alarm;
};

// ── the time base ───────────────────────────────────────────────

timekeeping::timekeeper_config make_config() noexcept
{
    timekeeping::timekeeper_config cfg{};
    cfg.max_update_interval = std::chrono::milliseconds{200};
    cfg.max_frequency_adjust_ppm = 100'000;
    return cfg;
}

// Constructed before any other static initialiser (priority 101), so board_init() may run from
// an early constructor where the C runtime calls no board hook (picolibc crt0).
irq_lock g_lock [[gnu::init_priority(101)]];
timer0_clocksource g_counter [[gnu::init_priority(101)]];
timekeeping::timekeeper g_tk [[gnu::init_priority(101)]](g_counter, g_lock, make_config());
timer1_clockevent g_alarm [[gnu::init_priority(101)]](g_counter);
wfi_wait g_wait [[gnu::init_priority(101)]](g_tk, g_alarm);
compat::timekeeper_clock g_runtime_clock [[gnu::init_priority(101)]](g_tk);

[[noreturn]] void panic(const char* what) noexcept
{
    console_write("PANIC: ");
    console_write(what);
    console_write("\n");
    for (;;)
    {
        asm volatile("wfi");
    }
}

} // namespace

// ── console ─────────────────────────────────────────────────────

void console_write(const char* text) noexcept
{
    mps2::cmsdk_uart& u = mps2::uart0();
    for (const char* p = text; *p != '\0'; ++p)
    {
        while ((u.state & 1U) != 0U)
        {
        }
        u.data = static_cast<uint8_t>(*p);
    }
}

void console_int(int64_t value) noexcept
{
    char buf[24];
    char* p = &buf[sizeof(buf) - 1];
    *p = '\0';
    const bool negative = value < 0;
    uint64_t v = negative ? (~static_cast<uint64_t>(value) + 1U) : static_cast<uint64_t>(value);
    do
    {
        *--p = static_cast<char>('0' + static_cast<char>(v % 10U));
        v /= 10U;
    } while (v != 0U);
    if (negative)
    {
        *--p = '-';
    }
    console_write(p);
}

// ── test controls ───────────────────────────────────────────────

int set_realtime_ns(int64_t unix_ns) noexcept
{
    return static_cast<int>(g_tk.set_realtime(realtime_time{nanoseconds{unix_ns}}));
}

int step_realtime_ns(int64_t delta_ns) noexcept
{
    return static_cast<int>(g_tk.step_realtime(nanoseconds{delta_ns}));
}

int set_frequency_ppm(int32_t ppm) noexcept
{
    return static_cast<int>(g_tk.set_frequency(frequency_offset::from_ppb(int64_t{ppm} * 1000)));
}

resources measure() noexcept
{
    const uint32_t* p = __stack_bottom__;
    while (p < __stack_top__ && *p == k_stack_paint)
    {
        ++p;
    }
    const auto bottom = reinterpret_cast<uintptr_t>(__stack_bottom__);
    const auto top = reinterpret_cast<uintptr_t>(__stack_top__);
    const auto mark = reinterpret_cast<uintptr_t>(p);
    resources r{};
    r.stack_size_bytes = static_cast<uint32_t>(top - bottom);
    r.stack_used_bytes = static_cast<uint32_t>(top - mark);
    r.sbrk_calls = board_sbrk_calls();
    r.timekeeper_updates = static_cast<uint32_t>(g_tk.stats().updates);
    r.clockevent_irqs = g_alarm.irqs();
    return r;
}

} // namespace board

// ── reset-time initialisation and interrupt handlers ────────────

extern "C" void chronos_board_init()
{
    using namespace board;
    mps2::cmsdk_uart& u = mps2::uart0();
    u.bauddiv = 16U;
    u.ctrl = 1U;

    g_counter.start();
    if (g_tk.init() != chronos::errc::ok)
    {
        panic("timekeeper init");
    }
    g_alarm.cancel();
    mps2::nvic_iser0() = 1U << mps2::k_timer1_irq;

    mps2::systick& st = mps2::sys_tick();
    st.rvr = (mps2::k_sysclk_hz / k_update_hz) - 1U;
    st.cvr = 0U;
    st.csr = 7U;

    if (chronos::compat::register_clock_provider(g_runtime_clock) != chronos::errc::ok ||
        chronos::compat::register_clock_writer(g_runtime_clock) != chronos::errc::ok ||
        chronos::compat::register_wait_environment(g_wait) != chronos::errc::ok)
    {
        panic("compat registration");
    }
}

extern "C" void chronos_board_exit(int code)
{
    board::console_write("board: main returned ");
    board::console_int(code);
    board::console_write("\n");
    for (;;)
    {
        asm volatile("wfi");
    }
}

extern "C" void SysTick_Handler()
{
    board::g_tk.update();
}

extern "C" void TIMER0_IRQHandler()
{
    board::mps2::timer0().intstatus = 1U;
}

extern "C" void TIMER1_IRQHandler()
{
    board::g_alarm.on_irq();
}

extern "C" void chronos_board_fault()
{
    board::panic("fault");
}

// ── C view (board_c.h) ──────────────────────────────────────────

extern "C" void board_console_write(const char* text)
{
    board::console_write(text);
}

extern "C" void board_console_int(long long value)
{
    board::console_int(value);
}

extern "C" int board_set_realtime_ns(long long unix_ns)
{
    return board::set_realtime_ns(unix_ns);
}

extern "C" int board_step_realtime_ns(long long delta_ns)
{
    return board::step_realtime_ns(delta_ns);
}

extern "C" unsigned board_stack_used_bytes(void)
{
    return board::measure().stack_used_bytes;
}
