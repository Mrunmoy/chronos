// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Short holdover entry after reference silence (accelerated).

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
    (void)tk.init();
    chronos::discipline::discipline_config cfg{};
    cfg.time_constant_s = 8;
    cfg.acquisition_samples = 4;
    cfg.acquisition_min_span = 4s;
    cfg.reference_timeout = 8s;
    cfg.target_max_error = 10ms;
    cfg.holdover_max_duration = 60s;
    chronos::discipline::timekeeper_clock clock(tk);
    chronos::discipline::clock_discipline<4> disc(clock, cfg);
    (void)disc.engine().init();
    constexpr int64_t k_utc0 = 1'767'225'600LL * 1'000'000'000LL;
    chronos::monotonic_time next = tk.monotonic_now();
    auto step = [&](bool feed) {
        counter.advance(1'000'000'000ULL);
        tk.update();
        if (tk.monotonic_now() >= next)
        {
            next = disc.engine().service();
        }
        if (!feed)
        {
            return;
        }
        chronos::sync::time_observation o{};
        o.source = 1;
        o.kind = chronos::sync::reference_kind::ntp;
        o.trust = chronos::trust_level::authenticated;
        o.local = tk.monotonic_now();
        o.reference = chronos::realtime_time{
            chronos::nanoseconds{k_utc0 + tk.monotonic_now().time_since_epoch().count()}};
        o.uncertainty = 1us;
        o.stratum = 1;
        disc.engine().on_observation(o);
    };
    for (int i = 0; i < 90; ++i)
    {
        step(true);
    }
    for (int i = 0; i < 15; ++i)
    {
        step(false);
    }
    const auto st = tk.quality().state;
    const bool ok = st == chronos::sync_state::holdover &&
                    disc.engine().stats().holdover_entries >= 1U;
    std::printf("holdover: state=%u entries=%u\n", static_cast<unsigned>(st),
                disc.engine().stats().holdover_entries);
    std::printf("holdover: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
