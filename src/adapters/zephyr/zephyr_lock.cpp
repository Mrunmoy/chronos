// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/zephyr/zephyr_lock.hpp"

namespace chronos::adapters::zephyr_rtos
{

void irq_lock_guard::lock() noexcept
{
    if (m_depth++ == 0U)
    {
        m_key = irq_lock();
    }
}

void irq_lock_guard::unlock() noexcept
{
    if (--m_depth == 0U)
    {
        irq_unlock(m_key);
    }
}

mutex_lock::mutex_lock() noexcept
{
    k_mutex_init(&m_mutex);
}

void mutex_lock::lock() noexcept
{
    (void)k_mutex_lock(&m_mutex, K_FOREVER);
}

void mutex_lock::unlock() noexcept
{
    (void)k_mutex_unlock(&m_mutex);
}

} // namespace chronos::adapters::zephyr_rtos
