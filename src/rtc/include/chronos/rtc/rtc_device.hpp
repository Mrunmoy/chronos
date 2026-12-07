// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file rtc_device.hpp
/// @brief Injected hardware real-time-clock interface.
///
/// An RTC is a local, free-running estimate of UTC. Chronos never treats it as synchronised or
/// trusted on its own: see boot.hpp for how a reading becomes an unsynchronised realtime
/// estimate with an honest uncertainty.
///
/// Devices report either a POSIX seconds count (counter RTCs) or UTC broken-down fields (BCD
/// RTCs); to_posix()/from_posix() convert. RTCs kept in local time are not supported: convert
/// in the driver. Leap seconds cannot be represented (second is 0..59).

#pragma once

#include "chronos/calendar/civil.hpp"
#include "chronos/calendar/instant.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::rtc
{

enum class rtc_format : uint8_t
{
    seconds,     ///< POSIX seconds count (+ optional sub-second nanoseconds).
    broken_down, ///< UTC calendar fields.
};

/// @brief A device time value in the device's native representation.
struct rtc_time
{
    rtc_format format{rtc_format::seconds};
    int64_t seconds{0};           ///< POSIX seconds (format seconds).
    uint32_t nanoseconds{0};      ///< Sub-second part (format seconds; 0 if the device has none).
    calendar::civil_time civil{}; ///< UTC fields incl. civil.nanosecond (format broken_down).
};

/// @brief Validity flags reported with every read.
struct rtc_status
{
    bool time_valid{false};         ///< Time was set and has not been lost since.
    bool oscillator_stopped{false}; ///< Oscillator-stop / power-loss flag latched by the device.
    bool battery_low{false};
};

/// @brief Static characteristics of a device.
struct rtc_info
{
    nanoseconds resolution{std::chrono::seconds{1}}; ///< Read granularity (> 0).
    bool battery_backed{false};                      ///< Keeps time while main power is off.
    uint32_t drift_bound_ppb{100'000}; ///< |frequency error| bound over its operating range.
    int64_t min_year{1970};            ///< Representable years (e.g. 2000..2099 for 2-digit BCD).
    int64_t max_year{2099};
};

/// @brief Hardware RTC driver.
///
/// Context: called from thread context only (bus transactions may block for milliseconds);
/// never from an ISR. Implementations must not call back into Chronos.
class rtc_device
{
public:
    /// @brief Read the current time. The device truncates: the true time is in
    ///        [reading, reading + resolution).
    /// @return errc::ok, or a bus/device error (errc::unavailable, errc::timeout, ...).
    [[nodiscard]] virtual errc read(rtc_time& out, rtc_status& status) noexcept = 0;

    /// @brief Set the time; clears the oscillator-stopped flag and marks the time valid.
    ///        Counter devices that restart their sub-second divider on write are set best at
    ///        a second boundary (see writeback.hpp).
    [[nodiscard]] virtual errc write(const rtc_time& t) noexcept = 0;

    [[nodiscard]] virtual rtc_info info() const noexcept = 0;

protected:
    ~rtc_device() = default;
};

/// @brief POSIX instant of a device value.
/// @return errc::invalid_argument for invalid fields or second == 60.
[[nodiscard]] constexpr result<calendar::posix_instant> to_posix(const rtc_time& t) noexcept
{
    if (t.format == rtc_format::broken_down)
    {
        return calendar::to_posix(t.civil, 0);
    }
    if (t.nanoseconds >= calendar::k_ns_per_s)
    {
        return errc::invalid_argument;
    }
    return calendar::posix_instant{t.seconds, t.nanoseconds};
}

/// @brief Device value for POSIX instant @p t in @p format.
/// @return errc::out_of_range when the year is outside the device's [min_year, max_year].
[[nodiscard]] constexpr result<rtc_time>
from_posix(const calendar::posix_instant& t, rtc_format format, const rtc_info& info) noexcept
{
    const result<calendar::civil_time> c = calendar::to_civil(t, 0);
    if (!c)
    {
        return c.error();
    }
    if (c.value().year < info.min_year || c.value().year > info.max_year)
    {
        return errc::out_of_range;
    }
    rtc_time out{};
    out.format = format;
    if (format == rtc_format::broken_down)
    {
        out.civil = c.value();
    }
    else
    {
        out.seconds = t.seconds;
        out.nanoseconds = t.nanoseconds;
    }
    return out;
}

} // namespace chronos::rtc
