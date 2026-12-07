// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file freertos_lock.hpp
/// @brief core::lock_interface implementations over FreeRTOS primitives.
///
/// Which one to inject (single core):
/// * @ref critical_section_lock (taskENTER_CRITICAL): task-context writers that must not be
///   preempted by readers in tasks or ISRs. This is what makes plain (non-try) timekeeper reads
///   safe from any task priority: no reader can run while a write section is open. Cost: masks
///   interrupts up to configMAX_SYSCALL_INTERRUPT_PRIORITY for the few hundred cycles of a write.
/// * @ref isr_critical_section_lock (taskENTER_CRITICAL_FROM_ISR): writers running in an ISR
///   (e.g. a clockevent or tick hook calling timekeeper::update()).
/// * @ref mutex_lock (priority-inheritance mutex, statically allocated): task-context writers
///   only. A higher-priority task CAN preempt the writer inside its write section, so such
///   readers must use the timekeeper's try_* readers (bounded) or they would spin on the open
///   section while the writer cannot run (core::seqlock single-core rule).
///
/// SMP FreeRTOS (configNUMBER_OF_CORES > 1): taskENTER_CRITICAL takes the kernel's cross-core
/// locks, so the critical-section locks remain correct; the mutex rule above still applies to
/// readers on the writer's core.
///
/// Required configuration: configUSE_MUTEXES and configSUPPORT_STATIC_ALLOCATION for
/// mutex_lock. No heap use.
///
/// Validated: FreeRTOS V11.3.3 POSIX/Linux simulator port (host test, label "freertos") with
/// priority-based reader/writer tasks. Not built or run against a hardware port (ARM_CM3 etc.)
/// yet; on those ports only the documented FreeRTOS API contract is relied on.

#pragma once

#include "chronos/core/lock.hpp"

#include <FreeRTOS.h>
#include <semphr.h>

#include <cstdint>

namespace chronos::adapters::freertos
{

class critical_section_lock final : public core::lock_interface
{
public:
    void lock() noexcept override;
    void unlock() noexcept override;
};

class isr_critical_section_lock final : public core::lock_interface
{
public:
    static constexpr uint32_t k_max_nesting = 8;

    void lock() noexcept override;
    void unlock() noexcept override;

private:
    UBaseType_t m_saved[k_max_nesting]{};
    uint32_t m_depth{0};
};

class mutex_lock final : public core::lock_interface
{
public:
    /// @note Construct before the scheduler starts or from a task (creates the mutex).
    mutex_lock() noexcept;

    mutex_lock(const mutex_lock&) = delete;
    mutex_lock& operator=(const mutex_lock&) = delete;

    void lock() noexcept override;
    void unlock() noexcept override;

private:
    StaticSemaphore_t m_storage{};
    SemaphoreHandle_t m_handle{nullptr};
};

} // namespace chronos::adapters::freertos
