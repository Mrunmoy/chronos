// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file fakes.hpp
/// @brief Virtual-time provider, writer and wait environment for compat tests.

#pragma once

#include "chronos/compat/registry.hpp"
#include "chronos/compat/runtime_clock.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>

namespace chronos::compat::test
{

/// Every domain is an independent atomic value (thread-safe reads, set by the test).
class fake_provider final : public clock_provider
{
public:
    fake_provider()
    {
        for (auto& v : m_values)
        {
            v.store(0, std::memory_order_relaxed);
        }
        for (auto& e : m_errors)
        {
            e.store(errc::ok, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] result<nanoseconds> now(clock_id id) const noexcept override
    {
        const auto i = static_cast<size_t>(id);
        const errc e = m_errors[i].load(std::memory_order_acquire);
        if (e != errc::ok)
        {
            return e;
        }
        return nanoseconds{m_values[i].load(std::memory_order_acquire)};
    }

    [[nodiscard]] result<nanoseconds> resolution(clock_id) const noexcept override
    {
        return nanoseconds{m_resolution};
    }

    void set(clock_id id, int64_t ns)
    {
        m_values[static_cast<size_t>(id)].store(ns, std::memory_order_release);
    }

    void fail(clock_id id, errc e)
    {
        m_errors[static_cast<size_t>(id)].store(e, std::memory_order_release);
    }

    /// Advance every domain by @p ns (all clocks tick at the same rate).
    void advance(int64_t ns)
    {
        for (auto& v : m_values)
        {
            v.fetch_add(ns, std::memory_order_acq_rel);
        }
    }

    int64_t m_resolution{40};

private:
    std::array<std::atomic<int64_t>, k_clock_id_count> m_values;
    std::array<std::atomic<errc>, k_clock_id_count> m_errors;
};

class fake_writer final : public clock_writer
{
public:
    [[nodiscard]] errc set(clock_id id, nanoseconds since_epoch) noexcept override
    {
        last_id = id;
        last_value = since_epoch;
        ++calls;
        return outcome;
    }

    errc outcome{errc::ok};
    clock_id last_id{clock_id::monotonic};
    nanoseconds last_value{0};
    int calls{0};
};

/// "Suspends" by advancing the provider's virtual time to the deadline. A hook may change
/// the outcome or the clocks (e.g. step realtime) before each wait completes.
class fake_wait final : public wait_environment
{
public:
    explicit fake_wait(fake_provider& p)
        : m_provider(p)
    {
    }

    [[nodiscard]] errc wait_until(monotonic_time deadline) noexcept override
    {
        ++waits;
        last_deadline = deadline;
        if (before_wake)
        {
            const errc e = before_wake(waits);
            if (e != errc::ok)
            {
                return e;
            }
        }
        const result<nanoseconds> mono = m_provider.now(clock_id::monotonic);
        const int64_t step =
            deadline.time_since_epoch().count() - mono.value().count() - short_ns;
        short_ns = 0;
        if (step > 0)
        {
            m_provider.advance(step);
        }
        return errc::ok;
    }

    std::function<errc(int)> before_wake;
    int64_t short_ns{0}; ///< Next wait returns ok this far before its deadline.
    int waits{0};
    monotonic_time last_deadline{};

private:
    fake_provider& m_provider;
};

/// Registers the given objects for one test and always leaves the registry empty.
class registration_guard
{
public:
    registration_guard(const clock_provider* p, clock_writer* w, wait_environment* e)
        : m_p(p)
        , m_w(w)
        , m_e(e)
    {
        if (m_p != nullptr)
        {
            EXPECT_EQ(register_clock_provider(*m_p), errc::ok);
        }
        if (m_w != nullptr)
        {
            EXPECT_EQ(register_clock_writer(*m_w), errc::ok);
        }
        if (m_e != nullptr)
        {
            EXPECT_EQ(register_wait_environment(*m_e), errc::ok);
        }
    }

    ~registration_guard()
    {
        if (m_p != nullptr)
        {
            EXPECT_EQ(unregister_clock_provider(*m_p), errc::ok);
        }
        if (m_w != nullptr)
        {
            EXPECT_EQ(unregister_clock_writer(*m_w), errc::ok);
        }
        if (m_e != nullptr)
        {
            EXPECT_EQ(unregister_wait_environment(*m_e), errc::ok);
        }
    }

    registration_guard(const registration_guard&) = delete;
    registration_guard& operator=(const registration_guard&) = delete;

private:
    const clock_provider* m_p;
    clock_writer* m_w;
    wait_environment* m_e;
};

} // namespace chronos::compat::test
