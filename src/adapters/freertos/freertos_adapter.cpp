// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/freertos/freertos_lock.hpp"
#include "chronos/adapters/freertos/tick_integration.hpp"

#include <FreeRTOS.h>
#include <semphr.h>
#include <task.h>

#include <cstdint>
#include <type_traits>

namespace chronos::adapters::freertos
{
namespace
{

using signed_tick = std::make_signed_t<TickType_t>;

/// Signed distance from @p now to @p tick (wrap-safe for distances under half the range).
signed_tick until(TickType_t tick, TickType_t now) noexcept
{
    return static_cast<signed_tick>(static_cast<TickType_t>(tick - now));
}

} // namespace

// ── locks ───────────────────────────────────────────────────────

void critical_section_lock::lock() noexcept
{
    taskENTER_CRITICAL();
}

void critical_section_lock::unlock() noexcept
{
    taskEXIT_CRITICAL();
}

void isr_critical_section_lock::lock() noexcept
{
    const UBaseType_t saved = taskENTER_CRITICAL_FROM_ISR();
    configASSERT(m_depth < k_max_nesting);
    m_saved[m_depth++] = saved;
}

void isr_critical_section_lock::unlock() noexcept
{
    const UBaseType_t saved = m_saved[--m_depth];
    taskEXIT_CRITICAL_FROM_ISR(saved);
}

mutex_lock::mutex_lock() noexcept
    : m_handle(xSemaphoreCreateMutexStatic(&m_storage))
{
    configASSERT(m_handle != nullptr);
}

void mutex_lock::lock() noexcept
{
    const BaseType_t taken = xSemaphoreTake(m_handle, portMAX_DELAY);
    configASSERT(taken == pdTRUE);
    static_cast<void>(taken); // only inspected by configASSERT
}

void mutex_lock::unlock() noexcept
{
    const BaseType_t given = xSemaphoreGive(m_handle);
    configASSERT(given == pdTRUE);
    static_cast<void>(given);
}

// ── tick clocksource ────────────────────────────────────────────

tick_clocksource::tick_clocksource(uint32_t tolerance_ppm) noexcept
{
    m_info.frequency_hz = configTICK_RATE_HZ;
    m_info.width_bits = static_cast<uint32_t>(8U * sizeof(TickType_t));
    m_info.frequency_tolerance_ppm = tolerance_ppm;
    m_info.flags = ::chronos::clocksource::clocksource_flags::none;
}

uint64_t tick_clocksource::read() const noexcept
{
    return static_cast<uint64_t>(xTaskGetTickCountFromISR());
}

const ::chronos::clocksource::clocksource_info& tick_clocksource::info() const noexcept
{
    return m_info;
}

// ── tick driver ─────────────────────────────────────────────────

tick_driver::tick_driver(timekeeping::timekeeper& tk, TickType_t update_period_ticks) noexcept
    : m_tk(tk)
    , m_period(update_period_ticks)
{
    if (m_period == 0U)
    {
        const auto half_ns = static_cast<uint64_t>(tk.config().max_update_interval.count() / 2);
        const uint64_t ticks = (half_ns * configTICK_RATE_HZ) / 1'000'000'000U;
        m_period = static_cast<TickType_t>((ticks == 0U) ? 1U : ticks);
    }
    m_due.store(static_cast<TickType_t>(xTaskGetTickCount() + m_period), std::memory_order_relaxed);
}

void tick_driver::bind_current_task() noexcept
{
    m_task.store(xTaskGetCurrentTaskHandle(), std::memory_order_release);
}

TickType_t tick_driver::next_due() const noexcept
{
    const TickType_t now = xTaskGetTickCountFromISR();
    const TickType_t due = m_due.load(std::memory_order_acquire);
    if (!m_has_extra.load(std::memory_order_acquire))
    {
        return due;
    }
    const TickType_t extra = m_extra.load(std::memory_order_acquire);
    return (until(extra, now) < until(due, now)) ? extra : due;
}

BaseType_t tick_driver::on_tick_from_isr() noexcept
{
    BaseType_t woken = pdFALSE;
    TaskHandle_t task = m_task.load(std::memory_order_acquire);
    if (task == nullptr || m_notified.load(std::memory_order_relaxed))
    {
        return woken;
    }
    if (until(next_due(), xTaskGetTickCountFromISR()) <= 0)
    {
        m_notified.store(true, std::memory_order_relaxed);
        vTaskNotifyGiveFromISR(task, &woken);
    }
    return woken;
}

bool tick_driver::service(TickType_t max_wait) noexcept
{
    static_cast<void>(ulTaskNotifyTake(pdTRUE, max_wait) != 0U); // the count carries no data
    m_notified.store(false, std::memory_order_relaxed);
    const TickType_t now = xTaskGetTickCount();
    if (m_has_extra.load(std::memory_order_acquire) &&
        until(m_extra.load(std::memory_order_acquire), now) <= 0)
    {
        m_has_extra.store(false, std::memory_order_release);
    }
    if (until(m_due.load(std::memory_order_acquire), now) > 0)
    {
        return false;
    }
    m_tk.update();
    m_due.store(static_cast<TickType_t>(now + m_period), std::memory_order_release);
    m_updates.store(m_updates.load(std::memory_order_relaxed) + 1U, std::memory_order_relaxed);
    return true;
}

void tick_driver::set_extra_deadline(TickType_t tick) noexcept
{
    m_extra.store(tick, std::memory_order_release);
    m_has_extra.store(true, std::memory_order_release);
}

void tick_driver::clear_extra_deadline() noexcept
{
    m_has_extra.store(false, std::memory_order_release);
}

TickType_t tick_driver::clamp_idle_ticks(TickType_t expected_idle) const noexcept
{
    const signed_tick left = until(next_due(), xTaskGetTickCount());
    if (left <= 0)
    {
        return 0U;
    }
    const auto left_ticks = static_cast<TickType_t>(left);
    return (left_ticks < expected_idle) ? left_ticks : expected_idle;
}

} // namespace chronos::adapters::freertos
