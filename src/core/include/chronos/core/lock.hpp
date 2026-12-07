// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file lock.hpp
/// @brief Injected mutual-exclusion primitive for writer serialisation.
///
/// Chronos never chooses a locking mechanism itself. Bare-metal single-core systems inject an
/// interrupt-masking critical section, RTOS systems a mutex or scheduler lock, SMP systems a
/// spinlock. The @ref null_lock is correct only when all writers run in one execution context.

#pragma once

namespace chronos::core
{

/// @brief BasicLockable interface implemented by platform adapters.
class lock_interface
{
public:
    virtual void lock() noexcept = 0;
    virtual void unlock() noexcept = 0;

protected:
    ~lock_interface() = default;
};

/// @brief No-op lock for single-context writers.
class null_lock final : public lock_interface
{
public:
    void lock() noexcept override
    {
    }
    void unlock() noexcept override
    {
    }
};

/// @brief RAII guard over a @ref lock_interface.
class scoped_lock
{
public:
    explicit scoped_lock(lock_interface& l) noexcept
        : m_lock(l)
    {
        m_lock.lock();
    }

    ~scoped_lock() noexcept
    {
        m_lock.unlock();
    }

    scoped_lock(const scoped_lock&) = delete;
    scoped_lock& operator=(const scoped_lock&) = delete;

private:
    lock_interface& m_lock;
};

} // namespace chronos::core
