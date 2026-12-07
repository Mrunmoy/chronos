// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timekeeper_clock.hpp
/// @brief Runtime clock provider and writer backed by a timekeeping::timekeeper.

#pragma once

#include "chronos/compat/runtime_clock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

namespace chronos::compat
{

/// @brief Exposes every timekeeper domain to the runtime layer.
///
/// Reading uses the timekeeper's lock-free readers (thread context; see timekeeper.hpp).
/// As a @ref clock_writer it sets realtime through timekeeper::set_realtime(), so the
/// timekeeper's step_policy still applies; it is only reachable from clock_settime() when
/// the integrator registers it as the writer.
class timekeeper_clock final : public clock_provider, public clock_writer
{
public:
    /// @param tk Timekeeper; must outlive this object and any registration of it.
    explicit timekeeper_clock(timekeeping::timekeeper& tk) noexcept
        : m_tk(tk)
    {
    }

    timekeeper_clock(const timekeeper_clock&) = delete;
    timekeeper_clock& operator=(const timekeeper_clock&) = delete;

    [[nodiscard]] result<nanoseconds> now(clock_id id) const noexcept override;
    [[nodiscard]] result<nanoseconds> resolution(clock_id id) const noexcept override;

    /// @brief realtime: timekeeper::set_realtime() (errc::rejected by its step policy).
    ///        Every other domain: errc::not_supported (TAI follows realtime and the TAI-UTC
    ///        offset, which only the timekeeper's owner sets).
    [[nodiscard]] errc set(clock_id id, nanoseconds since_epoch) noexcept override;

private:
    timekeeping::timekeeper& m_tk;
};

} // namespace chronos::compat
