// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clockevent.hpp
/// @brief Hardware alarm abstraction ("notify me at a future time").
///
/// A clockevent device arms one hardware interrupt at a time. It expresses deadlines in the
/// ticks of the clocksource it is paired with (the pairing is the integrator's responsibility;
/// see clockevent_info::source_frequency_hz). Expiry is delivered to a single registered
/// handler in interrupt context; that handler must only do bounded, non-blocking work.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::clockevent
{

enum class clockevent_features : uint32_t
{
    none = 0,
    oneshot = 1U << 0U,         ///< Can arm a single future expiry (required for tickless).
    periodic = 1U << 1U,        ///< Can generate a fixed-rate tick.
    absolute = 1U << 2U,        ///< Accepts absolute compare values (no programming skew).
    stops_in_suspend = 1U << 3U ///< Will not wake the system from low-power states.
};

[[nodiscard]] constexpr clockevent_features operator|(clockevent_features a,
                                                      clockevent_features b) noexcept
{
    return static_cast<clockevent_features>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

[[nodiscard]] constexpr bool has_feature(clockevent_features set, clockevent_features f) noexcept
{
    return (static_cast<uint32_t>(set) & static_cast<uint32_t>(f)) != 0U;
}

struct clockevent_info
{
    uint64_t source_frequency_hz{0}; ///< Tick rate of the paired clocksource.
    clockevent_features features{clockevent_features::oneshot};
    uint64_t min_delta_ticks{1};       ///< Closest programmable expiry from "now".
    uint64_t max_delta_ticks{UINT32_MAX}; ///< Furthest programmable expiry from "now".
    nanoseconds wakeup_latency{0};     ///< Interrupt entry latency (informational).
};

/// @brief Expiry notification, invoked in interrupt context.
class clockevent_handler
{
public:
    virtual void on_clockevent(ticks now) noexcept = 0;

protected:
    ~clockevent_handler() = default;
};

/// @brief Hardware alarm driver interface.
class clockevent_device
{
public:
    [[nodiscard]] virtual const clockevent_info& info() const noexcept = 0;

    /// @brief Install (or with nullptr, remove) the expiry handler.
    /// @note After set_handler(nullptr) returns, the device must not invoke the old handler.
    virtual void set_handler(clockevent_handler* handler) noexcept = 0;

    /// @brief Arm one expiry at absolute paired-clocksource tick @p deadline.
    /// @return errc::ok; errc::out_of_range if the deadline is closer than min_delta_ticks or
    ///         further than max_delta_ticks (callers clamp and re-arm); errc::not_supported.
    /// @note A deadline already in the past must still fire (immediately), never be dropped.
    [[nodiscard]] virtual errc program(ticks deadline) noexcept = 0;

    /// @brief Disarm any pending expiry.
    virtual void cancel() noexcept = 0;

protected:
    ~clockevent_device() = default;
};

} // namespace chronos::clockevent
