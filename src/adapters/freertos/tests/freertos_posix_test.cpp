// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// FreeRTOS adapter test on the FreeRTOS POSIX/Linux simulator port (real kernel, real tick).
//
// Priority-based scenario (mission section 25): a high-priority reader task reads the clocks
// continuously while a low-priority writer task adjusts frequency and steps realtime, and a
// timekeeping service task, woken from the tick hook, runs timekeeper::update().
//   critical: writers use critical_section_lock; readers use plain reads.
//   mutex:    writers use mutex_lock; the high-priority reader can preempt a writer inside its
//             write section, so it uses bounded try_now() and counts retries.
// Usage: chronos_freertos_posix_test critical|mutex. Exit status 0 on success.

#include "chronos/adapters/freertos/freertos_lock.hpp"
#include "chronos/adapters/freertos/tick_integration.hpp"
#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <FreeRTOS.h>
#include <task.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace rtos = chronos::adapters::freertos;
using chronos::errc;

namespace
{

constexpr TickType_t k_run_ticks = 1500;
constexpr uint32_t k_stack_words = 16384;

chronos::adapters::linux_host::posix_clocksource g_cs;
chronos::core::lock_interface* g_lock = nullptr;
chronos::timekeeping::timekeeper* g_tk = nullptr;
rtos::tick_driver* g_driver = nullptr;
bool g_mutex_mode = false;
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

StaticTask_t g_service_tcb;
StaticTask_t g_reader_tcb;
StaticTask_t g_writer_tcb;
StaticTask_t g_control_tcb;
std::array<StackType_t, k_stack_words> g_service_stack;
std::array<StackType_t, k_stack_words> g_reader_stack;
std::array<StackType_t, k_stack_words> g_writer_stack;
std::array<StackType_t, k_stack_words> g_control_stack;

void service_task(void*)
{
    g_driver->bind_current_task();
    while (!g_stop.load())
    {
        static_cast<void>(g_driver->service(pdMS_TO_TICKS(20)));
    }
    vTaskSuspend(nullptr);
}

void reader_task(void*)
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
        vTaskDelay(1);
    }
    vTaskSuspend(nullptr);
}

void writer_task(void*)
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
        // Busy work so the tick frequently lands while this task runs (and, with the mutex,
        // inside a write section).
        for (int spin = 0; spin < 2000; ++spin)
        {
            std::atomic_signal_fence(std::memory_order_seq_cst); // keeps the loop
        }
    }
    vTaskSuspend(nullptr);
}

void control_task(void*)
{
    const TickType_t start = xTaskGetTickCount();
    vTaskDelay(k_run_ticks);
    g_stop.store(true);

    const TickType_t now = xTaskGetTickCount();
    const rtos::tick_clocksource ticks;
    if (ticks.read() < now || ticks.read() > static_cast<uint64_t>(now) + 2U)
    {
        fail("tick_clocksource does not follow xTaskGetTickCount");
    }
    if (ticks.info().frequency_hz != configTICK_RATE_HZ || ticks.info().width_bits != 8U * sizeof(TickType_t))
    {
        fail("tick_clocksource info");
    }
    const uint32_t expected_updates = (now - start) / g_driver->period_ticks();
    std::printf("mode=%s ticks=%u period=%u updates=%u reads=%llu retries=%llu writes=%llu late=%llu\n",
                g_mutex_mode ? "mutex" : "critical", static_cast<unsigned>(now - start),
                static_cast<unsigned>(g_driver->period_ticks()), g_driver->updates(),
                static_cast<unsigned long long>(g_reads.load()),
                static_cast<unsigned long long>(g_retries.load()),
                static_cast<unsigned long long>(g_writes.load()),
                static_cast<unsigned long long>(g_tk->stats().late_updates));
    if (g_driver->updates() + 2U < expected_updates)
    {
        fail("tick hook did not drive the expected number of updates");
    }
    if (g_reads.load() == 0U || g_writes.load() == 0U)
    {
        fail("reader or writer starved");
    }
    if (g_tk->stats().late_updates != 0U)
    {
        fail("late timekeeper updates");
    }
    if (g_driver->clamp_idle_ticks(100'000U) > g_driver->period_ticks())
    {
        fail("tickless clamp exceeds the update period");
    }
    g_driver->set_extra_deadline(xTaskGetTickCount() + 3U);
    if (g_driver->clamp_idle_ticks(100'000U) > 3U)
    {
        fail("tickless clamp ignores the extra deadline");
    }
    vTaskEndScheduler();
    vTaskSuspend(nullptr);
}

} // namespace

extern "C" void vApplicationTickHook()
{
    if (g_driver != nullptr)
    {
        static_cast<void>(g_driver->on_tick_from_isr());
    }
}

int main(int argc, char** argv)
{
    g_mutex_mode = argc > 1 && std::strcmp(argv[1], "mutex") == 0;
    static rtos::critical_section_lock critical;
    static rtos::mutex_lock mutex;
    g_lock = g_mutex_mode ? static_cast<chronos::core::lock_interface*>(&mutex) : &critical;

    chronos::timekeeping::timekeeper_config cfg;
    cfg.max_update_interval = chronos::milliseconds{100};
    static chronos::timekeeping::timekeeper tk(g_cs, *g_lock, cfg);
    g_tk = &tk;
    g_base_before = g_cs.read();
    if (tk.init() != errc::ok)
    {
        std::fprintf(stderr, "FAIL: init\n");
        return 1;
    }
    g_base_after = g_cs.read();
    static rtos::tick_driver driver(tk, 10);
    g_driver = &driver;

    xTaskCreateStatic(service_task, "service", k_stack_words, nullptr, 5, g_service_stack.data(), &g_service_tcb);
    xTaskCreateStatic(reader_task, "reader", k_stack_words, nullptr, 6, g_reader_stack.data(), &g_reader_tcb);
    xTaskCreateStatic(writer_task, "writer", k_stack_words, nullptr, 2, g_writer_stack.data(), &g_writer_tcb);
    xTaskCreateStatic(control_task, "control", k_stack_words, nullptr, 7, g_control_stack.data(), &g_control_tcb);
    vTaskStartScheduler();

    const bool ok = g_failures.load() == 0U;
    std::printf("%s\n", ok ? "CHRONOS-FREERTOS PASS" : "CHRONOS-FREERTOS FAIL");
    return ok ? 0 : 1;
}
