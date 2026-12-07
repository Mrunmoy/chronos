// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/adapters/linux/pthread_lock.hpp"

#include <cstdlib>

namespace chronos::adapters::linux_host
{

pthread_lock::pthread_lock(bool priority_inherit) noexcept
{
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0)
    {
        std::abort();
    }
    // Error-checking type turns a recursive writer (a contract violation) into an abort instead
    // of a silent deadlock.
    if (pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK) != 0 ||
        (priority_inherit && pthread_mutexattr_setprotocol(&attr, PTHREAD_PRIO_INHERIT) != 0) ||
        pthread_mutex_init(&m_mutex, &attr) != 0)
    {
        std::abort();
    }
    if (pthread_mutexattr_destroy(&attr) != 0)
    {
        std::abort();
    }
}

pthread_lock::~pthread_lock()
{
    if (pthread_mutex_destroy(&m_mutex) != 0)
    {
        std::abort();
    }
}

void pthread_lock::lock() noexcept
{
    if (pthread_mutex_lock(&m_mutex) != 0)
    {
        std::abort();
    }
}

void pthread_lock::unlock() noexcept
{
    if (pthread_mutex_unlock(&m_mutex) != 0)
    {
        std::abort();
    }
}

bool pthread_lock::try_lock() noexcept
{
    return pthread_mutex_trylock(&m_mutex) == 0;
}

} // namespace chronos::adapters::linux_host
