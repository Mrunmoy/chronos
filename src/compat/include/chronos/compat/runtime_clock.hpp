// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file runtime_clock.hpp
/// @brief Interfaces through which the C/C++ runtime integration reaches Chronos clocks.
///
/// The compat layer never owns clock state. An integrator registers (see registry.hpp):
/// * one @ref clock_provider: the read side used by every chronos_* function and every
///   standard-runtime hook (native, standard and hybrid API modes share it);
/// * optionally one @ref clock_writer: present only where policy allows clock_settime();
/// * optionally one @ref wait_environment: the RTOS / bare-metal primitive that suspends the
///   caller until a monotonic deadline. Without it every sleep function fails; Chronos never
///   emulates suspension.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

namespace chronos::compat
{

/// @brief Read access to the Chronos clock domains.
///
/// @note Implementations must be callable concurrently from every thread that may call a
///       time function. Calls from interrupt handlers are only allowed if the implementation
///       documents it (the timekeeper adapter does not: its readers may spin on a writer).
class clock_provider
{
public:
    /// @brief Current value of clock @p id as nanoseconds since that clock's epoch.
    /// @return errc::not_supported for a domain the provider does not offer;
    ///         errc::unsynchronised when the domain exists but has no defined value yet
    ///         (e.g. TAI with an unknown TAI-UTC offset).
    [[nodiscard]] virtual result<nanoseconds> now(clock_id id) const noexcept = 0;

    /// @brief Granularity of clock @p id (positive).
    [[nodiscard]] virtual result<nanoseconds> resolution(clock_id id) const noexcept = 0;

protected:
    ~clock_provider() = default;
};

/// @brief Policy-gated write access (clock_settime). Register one only where setting the
///        clock from application code is allowed.
class clock_writer
{
public:
    /// @brief Set clock @p id to @p since_epoch.
    /// @return errc::not_supported for a clock that cannot be set (monotonic domains);
    ///         errc::rejected when the owner's step policy refuses the change.
    [[nodiscard]] virtual errc set(clock_id id, nanoseconds since_epoch) noexcept = 0;

protected:
    ~clock_writer() = default;
};

/// @brief Execution-environment hook that suspends the calling context.
class wait_environment
{
public:
    /// @brief Suspend the caller until the registered provider's monotonic clock has reached
    ///        @p deadline, or until the wait is interrupted.
    /// @return errc::ok once the deadline has passed (the compat layer re-checks and waits
    ///         again if it has not); errc::cancelled when interrupted early (reported as
    ///         EINTR); errc::not_supported when the calling context cannot block.
    [[nodiscard]] virtual errc wait_until(monotonic_time deadline) noexcept = 0;

protected:
    ~wait_environment() = default;
};

} // namespace chronos::compat
