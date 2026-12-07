// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file fake_rtc.hpp
/// @brief Test doubles: a scripted RTC and a manually advanced clock_reader.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/rtc/rtc_device.hpp"

namespace chronos::rtc::test
{

class fake_rtc final : public rtc_device
{
public:
    rtc_time value{};
    rtc_status status{true, false, false};
    rtc_info device_info{};
    errc read_error{errc::ok};
    errc write_error{errc::ok};
    int reads{0};
    int writes{0};
    rtc_time last_written{};

    [[nodiscard]] errc read(rtc_time& out, rtc_status& st) noexcept override
    {
        ++reads;
        if (read_error != errc::ok)
        {
            return read_error;
        }
        out = value;
        st = status;
        return errc::ok;
    }

    [[nodiscard]] errc write(const rtc_time& t) noexcept override
    {
        if (write_error != errc::ok)
        {
            return write_error;
        }
        ++writes;
        last_written = t;
        value = t;
        status = rtc_status{true, false, false};
        return errc::ok;
    }

    [[nodiscard]] rtc_info info() const noexcept override
    {
        return device_info;
    }
};

/// Monotonic clock that advances by @ref step on every read (models the RTC bus read time).
class stepping_clock final : public core::clock_reader
{
public:
    mutable monotonic_time now{};
    nanoseconds step{0};

    [[nodiscard]] monotonic_time monotonic_now() const noexcept override
    {
        const monotonic_time t = now;
        now += step;
        return t;
    }
    [[nodiscard]] realtime_time realtime_now() const noexcept override
    {
        return realtime_time{};
    }
    [[nodiscard]] realtime_time to_realtime(monotonic_time) const noexcept override
    {
        return realtime_time{};
    }
    [[nodiscard]] clock_quality quality() const noexcept override
    {
        return clock_quality{};
    }
};

} // namespace chronos::rtc::test
