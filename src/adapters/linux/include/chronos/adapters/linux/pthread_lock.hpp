// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file pthread_lock.hpp
/// @brief core::lock_interface over a POSIX mutex.
///
/// Required platform capabilities: POSIX threads; PTHREAD_PRIO_INHERIT where requested.
/// Context: thread context only (never from signal handlers). SMP-safe. Not recursive: a writer
/// must not re-enter a timekeeper writer from inside another writer call.
///
/// A pthread mutex is used rather than std::mutex because std::mutex::lock() reports failure by
/// throwing, which is not available in -fno-exceptions library code; a failed lock/unlock here
/// is a broken invariant and aborts.
///
/// Validated: host unit tests (mutual exclusion under contention, TSan), timekeeper concurrency.

#pragma once

#include "chronos/core/lock.hpp"

#include <pthread.h>

namespace chronos::adapters::linux_host
{

class pthread_lock final : public core::lock_interface
{
public:
    /// @param priority_inherit Use PTHREAD_PRIO_INHERIT (recommended when real-time threads
    ///        read and update clocks at different priorities).
    explicit pthread_lock(bool priority_inherit = false) noexcept;
    ~pthread_lock();

    pthread_lock(const pthread_lock&) = delete;
    pthread_lock& operator=(const pthread_lock&) = delete;

    void lock() noexcept override;
    void unlock() noexcept override;

    /// @brief Non-blocking attempt; true when the lock was taken.
    [[nodiscard]] bool try_lock() noexcept;

private:
    pthread_mutex_t m_mutex{};
};

} // namespace chronos::adapters::linux_host
