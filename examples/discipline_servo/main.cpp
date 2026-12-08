// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Feed synthetic NTP-like observations until synchronised.

#include "example_counter.hpp"

#include <chronos/discipline/discipline.hpp>
#include <chronos/sync/observation.hpp>
#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

int main()
{
    using namespace std::chrono_literals;
    chronos::examples::sim_counter counter(1'000'000'000, 64);
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper_config tkc;
    tkc.max_update_interval = 1s;
    chronos::timekeeping::timekeeper tk(counter, lock, tkc);
    if (tk.init() != chronos::errc::ok)
    {
        std::printf("discipline_servo: FAIL tk\n");
        return 1;
    }
    chronos::discipline::discipline_config cfg{};
    cfg.time_constant_s = 8;
    cfg.acquisition_samples = 4;
    cfg.acquisition_min_span = 4s;
    cfg.reference_timeout = 30s;
    cfg.target_max_error = 10ms;
    chronos::discipline::timekeeper_clock clock(tk);
    chronos::discipline::clock_discipline<4> disc(clock, cfg);
    if (disc.engine().init() != chronos::errc::ok)
    {
        std::printf("discipline_servo: FAIL disc\n");
        return 1;
    }
    constexpr int64_t k_utc0 = 1'767'225'600LL * 1'000'000'000LL;
    chronos::monotonic_time next = tk.monotonic_now();
    for (int i = 0; i < 90; ++i)
    {
        counter.advance(1'000'000'000ULL);
        tk.update();
        if (tk.monotonic_now() >= next)
        {
            next = disc.engine().service();
        }
        chronos::sync::time_observation o{};
        o.source = 1;
        o.kind = chronos::sync::reference_kind::ntp;
        o.trust = chronos::trust_level::authenticated;
        o.local = tk.monotonic_now();
        o.reference = chronos::realtime_time{
            chronos::nanoseconds{k_utc0 + static_cast<int64_t>(i + 1) * 1'000'000'000LL}};
        o.uncertainty = 1us;
        o.stratum = 1;
        o.leap = chronos::leap_indicator::none;
        disc.engine().on_observation(o);
    }
    const auto st = tk.quality().state;
    const bool ok = st == chronos::sync_state::synchronised ||
                    st == chronos::sync_state::acquiring;
    std::printf("discipline_servo: state=%u steps=%u\n", static_cast<unsigned>(st),
                disc.engine().stats().steps);
    std::printf("discipline_servo: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
