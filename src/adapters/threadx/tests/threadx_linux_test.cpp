// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// ThreadX adapter test on the Eclipse ThreadX Linux simulation port (real kernel, real tick).
//
// Priority-based scenario: a high-priority reader thread reads the clocks continuously, a
// low-priority writer thread adjusts frequency and steps realtime, and an update thread runs
// update_loop. In ThreadX, a lower number means a higher priority.
//   interrupt: the lock is interrupt_lock; readers use plain reads.
//   mutex:     the lock is mutex_lock; the high-priority reader can preempt a writer inside its
//              write section, so it uses bounded try_now() and counts retries.
// Usage: chronos_threadx_linux_test interrupt|mutex. tx_kernel_enter() does not return, so the
// control thread ends the process with the exit status (0 on success).

#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/adapters/threadx/threadx_adapter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <tx_api.h>

#include <unistd.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>

namespace tx = chronos::adapters::threadx;
using chronos::errc;

namespace
{

constexpr ULONG k_run_ticks = 3 * TX_TIMER_TICKS_PER_SECOND;
constexpr ULONG k_stack_bytes = 16384;

chronos::adapters::linux_host::posix_clocksource g_cs;
bool g_mutex_mode = false;
std::optional<tx::interrupt_lock> g_interrupt_lock;
std::optional<tx::mutex_lock> g_mutex_lock;
std::optional<chronos::timekeeping::timekeeper> g_tk;
std::optional<tx::update_loop> g_loop;
uint64_t g_base_before = 0;
uint64_t g_base_after = 0;

std::atomic<bool> g_stop{false};
std::atomic<uint32_t> g_failures{0};
std::atomic<uint64_t> g_reads{0};
std::atomic<uint64_t> g_retries{0};
std::atomic<uint64_t> g_writes{0};

void fail(const char* what)
{
    std::fprintf(stderr, "FAIL: %s\n", what);
    g_failures.fetch_add(1);
}

TX_THREAD g_update_thread;
TX_THREAD g_reader_thread;
TX_THREAD g_writer_thread;
TX_THREAD g_control_thread;
alignas(16) std::array<unsigned char, k_stack_bytes> g_update_stack;
alignas(16) std::array<unsigned char, k_stack_bytes> g_reader_stack;
alignas(16) std::array<unsigned char, k_stack_bytes> g_writer_stack;
alignas(16) std::array<unsigned char, k_stack_bytes> g_control_stack;
char g_update_name[] = "update";
char g_reader_name[] = "reader";
char g_writer_name[] = "writer";
char g_control_name[] = "control";

void update_entry(ULONG)
{
    g_loop->run(g_stop);
    static_cast<void>(tx_thread_suspend(tx_thread_identify()));
}

void reader_entry(ULONG)
{
    int64_t last_mono = INT64_MIN;
    while (!g_stop.load())
    {
        for (int i = 0; i < 200; ++i)
        {
            const uint64_t before = g_cs.read();
            int64_t raw = 0;
            int64_t mono = 0;
            if (g_mutex_mode)
            {
                const auto r = g_tk->try_now(chronos::clock_id::raw_monotonic, 16);
                const auto m = g_tk->try_now(chronos::clock_id::monotonic, 16);
                if (!r || !m)
                {
                    g_retries.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                raw = r.value().count();
                mono = m.value().count();
            }
            else
            {
                raw = g_tk->raw_monotonic_now().time_since_epoch().count();
                mono = g_tk->monotonic_now().time_since_epoch().count();
            }
            const uint64_t after = g_cs.read();
            // Raw time equals counter - base, with base read between g_base_before/after.
            if (raw < static_cast<int64_t>(before - g_base_after) ||
                raw > static_cast<int64_t>(after - g_base_before))
            {
                fail("raw_monotonic outside the kernel clock bracket");
            }
            if (mono < last_mono)
            {
                fail("monotonic went backwards");
            }
            last_mono = mono;
            g_reads.fetch_add(1, std::memory_order_relaxed);
        }
        static_cast<void>(tx_thread_sleep(1));
    }
    static_cast<void>(tx_thread_suspend(tx_thread_identify()));
}

void writer_entry(ULONG)
{
    int32_t sign = 1;
    while (!g_stop.load())
    {
        sign = -sign;
        if (g_tk->set_frequency(chronos::frequency_offset::from_ppb(sign * 2000)) != errc::ok)
        {
            fail("set_frequency");
        }
        if (g_tk->step_realtime(chronos::milliseconds{sign}) != errc::ok)
        {
            fail("step_realtime");
        }
        g_writes.fetch_add(1, std::memory_order_relaxed);
        // Busy work so the tick often lands while this thread runs (and, with the mutex, inside
        // a write section).
        for (int spin = 0; spin < 2000; ++spin)
        {
            std::atomic_signal_fence(std::memory_order_seq_cst); // keeps the loop
        }
        // The Linux port does not time-slice equal priorities by default; let lower ones run.
        static_cast<void>(tx_thread_relinquish());
    }
    static_cast<void>(tx_thread_suspend(tx_thread_identify()));
}

void create(TX_THREAD& t, char* name, void (*entry)(ULONG), std::array<unsigned char, k_stack_bytes>& stack,
            UINT priority)
{
    if (tx_thread_create(&t, name, entry, 0, stack.data(), k_stack_bytes, priority, priority, TX_NO_TIME_SLICE,
                         TX_AUTO_START) != TX_SUCCESS)
    {
        std::fprintf(stderr, "FAIL: tx_thread_create\n");
        _exit(1);
    }
}

void start_scenario()
{
    chronos::core::lock_interface* lock = nullptr;
    if (g_mutex_mode)
    {
        lock = &g_mutex_lock.emplace();
    }
    else
    {
        lock = &g_interrupt_lock.emplace();
    }
    chronos::timekeeping::timekeeper_config cfg;
    cfg.max_update_interval = chronos::milliseconds{200};
    g_base_before = g_cs.read();
    if (g_tk.emplace(g_cs, *lock, cfg).init() != errc::ok)
    {
        std::fprintf(stderr, "FAIL: init\n");
        _exit(1);
    }
    g_base_after = g_cs.read();
    g_loop.emplace(*g_tk);
    create(g_reader_thread, g_reader_name, reader_entry, g_reader_stack, 2);
    create(g_update_thread, g_update_name, update_entry, g_update_stack, 3);
    create(g_writer_thread, g_writer_name, writer_entry, g_writer_stack, 6);
}

void control_entry(ULONG)
{
    start_scenario();
    const ULONG start = tx_time_get();
    static_cast<void>(tx_thread_sleep(k_run_ticks));
    g_stop.store(true);
    static_cast<void>(tx_thread_sleep(2 * g_loop->period_ticks()));

    const ULONG now = tx_time_get();
    const tx::tick_clocksource ticks;
    if (ticks.read() < now || ticks.read() > static_cast<uint64_t>(now) + 2U)
    {
        fail("tick_clocksource does not follow tx_time_get");
    }
    if (ticks.info().frequency_hz != TX_TIMER_TICKS_PER_SECOND || ticks.info().width_bits != 8U * sizeof(ULONG))
    {
        fail("tick_clocksource info");
    }
    const auto expected_updates = static_cast<uint32_t>(k_run_ticks / g_loop->period_ticks());
    std::printf("mode=%s ticks=%u period=%u updates=%u reads=%llu retries=%llu writes=%llu late=%llu\n",
                g_mutex_mode ? "mutex" : "interrupt", static_cast<unsigned>(now - start),
                static_cast<unsigned>(g_loop->period_ticks()), g_loop->updates(),
                static_cast<unsigned long long>(g_reads.load()),
                static_cast<unsigned long long>(g_retries.load()),
                static_cast<unsigned long long>(g_writes.load()),
                static_cast<unsigned long long>(g_tk->stats().late_updates));
    if (g_loop->updates() + 2U < expected_updates)
    {
        fail("update_loop did not run the expected number of updates");
    }
    if (g_reads.load() == 0U || g_writes.load() == 0U)
    {
        fail("reader or writer starved");
    }
    if (g_tk->stats().late_updates != 0U)
    {
        fail("late timekeeper updates");
    }
    const bool ok = g_failures.load() == 0U;
    std::printf("%s\n", ok ? "CHRONOS-THREADX PASS" : "CHRONOS-THREADX FAIL");
    std::fflush(stdout);
    std::fflush(stderr);
    _exit(ok ? 0 : 1);
}

} // namespace

extern "C" void tx_application_define(void*)
{
    // Only the control thread: timekeeper::init() takes the lock, and mutex_lock may only be
    // taken from a thread (tx_mutex_get() with a wait fails in initialisation context).
    create(g_control_thread, g_control_name, control_entry, g_control_stack, 1);
}

int main(int argc, char** argv)
{
    g_mutex_mode = argc > 1 && std::strcmp(argv[1], "mutex") == 0;
    tx_kernel_enter();
    return 1; // not reached
}
