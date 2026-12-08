// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Simulated RTC boot estimate applied to a timekeeper.

#include "example_counter.hpp"

#include <chronos/rtc/boot.hpp>
#include <chronos/rtc/rtc_device.hpp>
#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

namespace
{

class fake_rtc final : public chronos::rtc::rtc_device
{
public:
    chronos::rtc::rtc_time value{};
    chronos::rtc::rtc_status status{true, false, false};
    chronos::rtc::rtc_info device_info{};

    [[nodiscard]] chronos::errc read(chronos::rtc::rtc_time& out,
                                     chronos::rtc::rtc_status& st) noexcept override
    {
        out = value;
        st = status;
        return chronos::errc::ok;
    }

    [[nodiscard]] chronos::errc write(const chronos::rtc::rtc_time& t) noexcept override
    {
        value = t;
        status = chronos::rtc::rtc_status{true, false, false};
        return chronos::errc::ok;
    }

    [[nodiscard]] chronos::rtc::rtc_info info() const noexcept override
    {
        return device_info;
    }
};

} // namespace

int main()
{
    using namespace std::chrono_literals;
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("rtc_boot: FAIL init\n");
        return 1;
    }
    // Give the timekeeper a small monotonic age so the RTC bus-read window is non-zero.
    counter.advance(5'000);
    tk.update();

    fake_rtc rtc;
    rtc.value.format = chronos::rtc::rtc_format::seconds;
    rtc.value.seconds = 1'800'000'000; // ~2027-01-15
    rtc.device_info.resolution = 1s;
    rtc.device_info.drift_bound_ppb = 20'000;

    // Use the same clock for estimate + apply so elapsed since estimate.at is non-negative.
    const auto est = chronos::rtc::estimate_boot_time(rtc, tk, nullptr);
    if (!est)
    {
        std::printf("rtc_boot: FAIL estimate (%d)\n", static_cast<int>(est.error()));
        return 1;
    }
    if (chronos::rtc::apply_boot_estimate(tk, est.value()) != chronos::errc::ok)
    {
        std::printf("rtc_boot: FAIL apply\n");
        return 1;
    }
    const bool ok = tk.quality().state == chronos::sync_state::unsynchronised &&
                    tk.realtime_now().time_since_epoch().count() > 0;
    std::printf("rtc_boot: state=%u realtime_ns=%lld\n",
                static_cast<unsigned>(tk.quality().state),
                static_cast<long long>(tk.realtime_now().time_since_epoch().count()));
    std::printf("rtc_boot: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
