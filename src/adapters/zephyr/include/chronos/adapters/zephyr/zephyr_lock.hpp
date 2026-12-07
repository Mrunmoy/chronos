// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file zephyr_lock.hpp
/// @brief core::lock_interface over Zephyr irq_lock and k_mutex.
///
/// * @ref irq_lock_guard — task- or ISR-context writers; masks IRQs for the write section.
/// * @ref mutex_lock — task-context writers with priority inheritance; readers that may preempt
///   a writer must use timekeeper try_* APIs.
///
/// No heap: mutex storage is embedded. Validated on Zephyr native_sim.

#pragma once

#include "chronos/core/lock.hpp"

#include <zephyr/kernel.h>

#include <cstdint>

namespace chronos::adapters::zephyr_rtos
{

class irq_lock_guard final : public core::lock_interface
{
public:
    void lock() noexcept override;
    void unlock() noexcept override;

private:
    unsigned int m_key{0};
    uint32_t m_depth{0};
};

class mutex_lock final : public core::lock_interface
{
public:
    mutex_lock() noexcept;

    mutex_lock(const mutex_lock&) = delete;
    mutex_lock& operator=(const mutex_lock&) = delete;

    void lock() noexcept override;
    void unlock() noexcept override;

private:
    struct k_mutex m_mutex{};
};

} // namespace chronos::adapters::zephyr_rtos
