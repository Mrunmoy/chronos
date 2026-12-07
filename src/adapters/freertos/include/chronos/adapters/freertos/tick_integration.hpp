// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file tick_integration.hpp
/// @brief FreeRTOS tick-count clocksource and the tick-hook / tickless-idle driver that keeps a
///        timekeeper updated.
///
/// Execution model: Chronos owns no task. The integrator creates one "timekeeping service" task
/// (statically, at the priority they choose) whose body calls tick_driver::service() in a loop.
/// The driver
/// * is poked from vApplicationTickHook() (ISR context) via on_tick_from_isr(), which notifies
///   the service task when an update is due (direct-to-task notification, no queue);
/// * clamps tickless idle periods so the processor never sleeps through a required update:
///   call clamp_idle_ticks() from configPRE_SLEEP_PROCESSING() (the hook every FreeRTOS
///   vPortSuppressTicksAndSleep() implementation invokes) and assign the result back;
/// * computes due times from xTaskGetTickCount(), so ticks that tickless idle steps over with
///   vTaskStepTick() (which do not call the tick hook) are still accounted for.
///
/// Additional deadlines (for example the next software timer from the timers module) are passed
/// with set_extra_deadline(); the earliest of the two is honoured by both the tick hook and the
/// idle clamp.
///
/// Required configuration: configUSE_TICK_HOOK = 1, configUSE_TASK_NOTIFICATIONS = 1; for
/// tickless, configUSE_TICKLESS_IDLE and a configPRE_SLEEP_PROCESSING definition.
///
/// Validated: FreeRTOS V11.3.3 POSIX/Linux simulator (tick hook + service task, real clock).
/// clamp_idle_ticks() is only exercised as a function in that test; it has not been run inside a
/// real configUSE_TICKLESS_IDLE port (no ARM_CM3 tickless run yet).

#pragma once

#include "chronos/clocksource/clocksource.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <FreeRTOS.h>
#include <task.h>

#include <atomic>
#include <cstdint>

namespace chronos::adapters::freertos
{

/// @brief Clocksource over the FreeRTOS tick count (resolution 1 / configTICK_RATE_HZ).
///
/// A portable fallback when no hardware counter is available to Chronos. Width is
/// 8 * sizeof(TickType_t). read() uses xTaskGetTickCountFromISR(), valid from tasks and from
/// ISRs at or below configMAX_SYSCALL_INTERRUPT_PRIORITY. Tickless idle advances the count in a
/// single step on wake-up; it never goes backwards.
class tick_clocksource final : public ::chronos::clocksource::clocksource
{
public:
    explicit tick_clocksource(uint32_t tolerance_ppm = 100) noexcept;

    [[nodiscard]] uint64_t read() const noexcept override;
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override;

private:
    ::chronos::clocksource::clocksource_info m_info{};
};

class tick_driver
{
public:
    /// @param tk Timekeeper to update; outlives the driver.
    /// @param update_period_ticks Update cadence; 0 picks half of tk's max_update_interval.
    explicit tick_driver(timekeeping::timekeeper& tk, TickType_t update_period_ticks = 0) noexcept;

    tick_driver(const tick_driver&) = delete;
    tick_driver& operator=(const tick_driver&) = delete;

    /// @brief Record the task that runs service(); call from that task before its loop.
    void bind_current_task() noexcept;

    /// @brief From vApplicationTickHook() (ISR context).
    /// @return pdTRUE when a higher-priority task was woken (hook context switches at tick end).
    BaseType_t on_tick_from_isr() noexcept;

    /// @brief Service-task body step: wait for a due notification (at most @p max_wait), then
    ///        update the timekeeper if an update is due.
    /// @return true when timekeeper::update() ran.
    bool service(TickType_t max_wait = portMAX_DELAY) noexcept;

    /// @brief One-shot additional absolute tick deadline (e.g. the next timer expiry). The
    ///        service task is woken when it is reached; it is then cleared.
    void set_extra_deadline(TickType_t tick) noexcept;
    void clear_extra_deadline() noexcept;

    /// @brief Tickless idle clamp: ticks the processor may sleep, at most @p expected_idle.
    ///        Called with the scheduler suspended (from configPRE_SLEEP_PROCESSING).
    [[nodiscard]] TickType_t clamp_idle_ticks(TickType_t expected_idle) const noexcept;

    [[nodiscard]] uint32_t updates() const noexcept
    {
        return m_updates.load(std::memory_order_relaxed);
    }
    [[nodiscard]] TickType_t period_ticks() const noexcept
    {
        return m_period;
    }

private:
    [[nodiscard]] TickType_t next_due() const noexcept;

    timekeeping::timekeeper& m_tk;
    TickType_t m_period;
    std::atomic<TickType_t> m_due{0};
    std::atomic<TickType_t> m_extra{0};
    std::atomic<bool> m_has_extra{false};
    std::atomic<bool> m_notified{false};
    std::atomic<TaskHandle_t> m_task{nullptr};
    std::atomic<uint32_t> m_updates{0};
};

} // namespace chronos::adapters::freertos
