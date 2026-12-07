// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clock_api.hpp
/// @brief Native C++ access to the registered runtime clocks (what posix_clock.h is built on).

#pragma once

#include "chronos/compat/posix_clock.h"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::compat
{

/// @brief Bound on wake/re-check rounds of one absolute sleep before it reports EINTR.
inline constexpr uint32_t k_max_wait_rounds = 16U;

/// @brief Map a platform clockid_t onto a Chronos clock domain.
/// @return errc::invalid_argument for ids Chronos does not serve (CPU-time clocks, ...).
[[nodiscard]] result<clock_id> from_posix_clock(clockid_t clock) noexcept;

/// @brief Read @p id from the registered provider.
/// @return errc::unavailable when no provider is registered; otherwise the provider's result.
[[nodiscard]] result<nanoseconds> now(clock_id id) noexcept;

/// @brief Suspend for @p duration on the monotonic clock via the registered wait environment.
/// @param remaining When interrupted (errc::cancelled), receives the unslept time if not null.
/// @return errc::unavailable without provider or wait environment; errc::cancelled when woken
///         early; errc::invalid_argument for a negative duration.
[[nodiscard]] errc sleep_for(nanoseconds duration, nanoseconds* remaining) noexcept;

/// @brief Suspend until clock @p id reads at least @p deadline (see chronos_clock_nanosleep).
[[nodiscard]] errc sleep_until(clock_id id, nanoseconds deadline) noexcept;

/// @brief errno value used by the C API for a Chronos error (0 for errc::ok).
[[nodiscard]] int to_errno(errc e) noexcept;

} // namespace chronos::compat
