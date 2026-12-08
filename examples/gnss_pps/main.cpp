// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include <chronos/gnss/gps_time.hpp>
#include <chronos/gnss/pps.hpp>

#include <array>
#include <cstdio>

int main()
{
    using namespace std::chrono_literals;
    const auto week = chronos::gnss::gps_week_of_date(2026, 12, 9);
    if (!week)
    {
        std::printf("gnss_pps: FAIL week\n");
        return 1;
    }
    chronos::gnss::pps_config cfg{};
    std::array<chronos::gnss::pps_window_entry, 8> window{};
    chronos::gnss::pps_engine eng(cfg, window);
    if (eng.config_status() != chronos::errc::ok)
    {
        std::printf("gnss_pps: FAIL config\n");
        return 1;
    }
    for (unsigned i = 1; i <= 6; ++i)
    {
        chronos::gnss::pps_capture cap{};
        cap.time = chronos::monotonic_time{chronos::nanoseconds{static_cast<int64_t>(i) *
                                                               1'000'000'000LL}};
        cap.edge = chronos::gnss::signal_edge::rising;
        (void)eng.on_edge(cap);
    }
    const bool ok = eng.state() == chronos::gnss::pps_state::locked ||
                    eng.statistics().accepted >= 4U;
    std::printf("gnss_pps: week=%u state=%u accepted=%llu\n", week.value(),
                static_cast<unsigned>(eng.state()),
                static_cast<unsigned long long>(eng.statistics().accepted));
    std::printf("gnss_pps: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
