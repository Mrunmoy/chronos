// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file registry.hpp
/// @brief Process-wide registration of the runtime clock provider, writer and wait hook.
///
/// Lifetime and concurrency rules (the same for all three slots):
/// * **Publication.** register_*() publishes the object with a release store; every reader
///   acquires it, so a reader that sees the pointer sees the fully constructed object.
///   Registering while other threads already call time functions is therefore safe.
/// * **Configuration calls are serialised by the integrator.** register_*() and
///   unregister_*() must not run concurrently with each other (call them from start-up code
///   or one management context). They use only atomic loads and stores, so they work on cores
///   without atomic read-modify-write instructions (ARMv6-M).
/// * **One object at a time.** register_*() fails with errc::busy while a slot is occupied;
///   replacing a provider is unregister followed by register.
/// * **Quiescence before destruction.** After unregister_*() returns, calls that loaded the
///   old pointer before the store may still be executing inside it. The object must stay
///   valid until every such call has returned: the integrator establishes that quiescent
///   point (scheduler stopped, all time users joined, or a grace period of its RTOS).
///   Chronos cannot detect it and never frees anything.
/// * **Nothing registered.** Every time function fails explicitly (ENOSYS in the C API);
///   no slot ever falls back to host time.

#pragma once

#include "chronos/compat/runtime_clock.hpp"
#include "chronos/core/error.hpp"

#include <atomic>

namespace chronos::compat
{

/// @brief One atomically published registration slot.
template <typename T>
class registry_slot
{
public:
    constexpr registry_slot() noexcept = default;
    registry_slot(const registry_slot&) = delete;
    registry_slot& operator=(const registry_slot&) = delete;

    /// @return errc::busy if an object is already registered.
    [[nodiscard]] errc attach(T& object) noexcept
    {
        if (m_ptr.load(std::memory_order_acquire) != nullptr)
        {
            return errc::busy;
        }
        m_ptr.store(&object, std::memory_order_release);
        return errc::ok;
    }

    /// @return errc::not_found if @p object is not the registered one (slot unchanged).
    [[nodiscard]] errc detach(const T& object) noexcept
    {
        if (m_ptr.load(std::memory_order_acquire) != &object)
        {
            return errc::not_found;
        }
        m_ptr.store(nullptr, std::memory_order_release);
        return errc::ok;
    }

    /// @brief Currently registered object or nullptr. Callable from any context.
    [[nodiscard]] T* get() const noexcept
    {
        return m_ptr.load(std::memory_order_acquire);
    }

private:
    std::atomic<T*> m_ptr{nullptr};
};

// ── process-wide registration ───────────────────────────────────

[[nodiscard]] errc register_clock_provider(const clock_provider& provider) noexcept;
[[nodiscard]] errc unregister_clock_provider(const clock_provider& provider) noexcept;
[[nodiscard]] const clock_provider* registered_clock_provider() noexcept;

[[nodiscard]] errc register_clock_writer(clock_writer& writer) noexcept;
[[nodiscard]] errc unregister_clock_writer(const clock_writer& writer) noexcept;
[[nodiscard]] clock_writer* registered_clock_writer() noexcept;

[[nodiscard]] errc register_wait_environment(wait_environment& env) noexcept;
[[nodiscard]] errc unregister_wait_environment(const wait_environment& env) noexcept;
[[nodiscard]] wait_environment* registered_wait_environment() noexcept;

} // namespace chronos::compat
