// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Standalone accelerated holdover qualification harness (simulated time, not 8 h wall).
// Distinct from continuous_endurance and repeated-stress soak.
// Exit 0 on PASS with required transitions + uncertainty contract; non-zero on FAIL.

#include "chronos/discipline/discipline.hpp"
#include "chronos/sync/observation.hpp"
#include "chronos/test/manual_counter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{

using namespace std::chrono_literals;
using chronos::errc;
using chronos::frequency_offset;
using chronos::nanoseconds;
using chronos::realtime_time;
using chronos::sync_state;
using chronos::trust_level;

constexpr int64_t k_ns = 1'000'000'000;
constexpr int64_t k_utc0 = 1'767'225'600LL * k_ns;
constexpr double k_osc_ppb = 25'000.0;

} // namespace

int main()
{
    chronos::test::manual_counter counter(1'000'000'000);
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper_config tkc;
    tkc.max_update_interval = 1s;
    chronos::timekeeping::timekeeper tk(counter, lock, tkc);
    if (tk.init() != errc::ok)
    {
        std::fprintf(stderr, "holdover_qual: timekeeper init failed\n");
        return 2;
    }

    chronos::discipline::discipline_config cfg{};
    cfg.time_constant_s = 8;
    cfg.acquisition_samples = 4;
    cfg.acquisition_min_span = 4s;
    cfg.reference_timeout = 8s;
    cfg.max_sample_age = 8s;
    cfg.target_max_error = 5ms;
    cfg.holdover_max_duration = 60s;
    cfg.holdover_max_error = 50ms;
    cfg.dispersion_rate = frequency_offset::from_ppb(50'000);
    cfg.frequency_uncertainty_floor = frequency_offset::from_ppb(100);

    chronos::discipline::timekeeper_clock clock(tk);
    chronos::discipline::clock_discipline<4> disc(clock, cfg);
    if (disc.engine().init() != errc::ok)
    {
        std::fprintf(stderr, "holdover_qual: discipline init failed\n");
        return 2;
    }

    int64_t true_ns = 0;
    double carry = 0.0;
    chronos::monotonic_time next_service = tk.monotonic_now();

    auto advance = [&](int64_t dt) {
        while (dt > 0)
        {
            const int64_t step = std::min<int64_t>(dt, 500'000'000);
            const double ticks = static_cast<double>(step) * (1.0 + k_osc_ppb * 1e-9) + carry;
            const auto whole = static_cast<uint64_t>(ticks);
            carry = ticks - static_cast<double>(whole);
            counter.advance(whole);
            tk.update();
            true_ns += step;
            dt -= step;
            if (tk.monotonic_now() >= next_service)
            {
                next_service = disc.engine().service();
            }
        }
    };

    auto deliver = [&](double error_ns) {
        chronos::sync::time_observation o{};
        o.source = 1;
        o.kind = chronos::sync::reference_kind::ntp;
        o.trust = trust_level::authenticated;
        o.local = tk.monotonic_now();
        o.reference = realtime_time{
            nanoseconds{k_utc0 + true_ns + static_cast<int64_t>(std::llround(error_ns))}};
        o.uncertainty = 1us;
        o.stratum = 1;
        o.leap = chronos::leap_indicator::none;
        disc.engine().on_observation(o);
    };

    auto realtime_error = [&]() -> int64_t {
        return tk.realtime_now().time_since_epoch().count() - (k_utc0 + true_ns);
    };

    std::vector<sync_state> transitions;
    auto note = [&](sync_state s) {
        if (transitions.empty() || transitions.back() != s)
        {
            transitions.push_back(s);
        }
    };

    uint64_t contract_fails = 0;
    int64_t max_err_entry = 0;
    int64_t max_err_peak = 0;
    bool growth = false;

    auto observe = [&]() {
        const auto q = tk.quality();
        note(q.state);
        const int64_t abs_err = std::llabs(realtime_error());
        if ((q.state == sync_state::synchronised || q.state == sync_state::holdover) &&
            q.max_error != nanoseconds::max() && abs_err > q.max_error.count())
        {
            ++contract_fails;
        }
        if (q.state == sync_state::holdover)
        {
            if (max_err_entry == 0)
            {
                max_err_entry = q.max_error.count();
            }
            if (q.max_error.count() > max_err_peak)
            {
                max_err_peak = q.max_error.count();
            }
            if (max_err_entry > 0 && q.max_error.count() > max_err_entry)
            {
                growth = true;
            }
        }
    };

    for (int i = 0; i < 90; ++i)
    {
        advance(k_ns);
        deliver(0.0);
        observe();
    }
    if (tk.quality().state != sync_state::synchronised)
    {
        std::fprintf(stderr, "holdover_qual: FAIL not synchronised after feed\n");
        return 3;
    }
    std::printf("holdover_qual: synchronised abs_err=%lld ns\n",
                static_cast<long long>(std::llabs(realtime_error())));

    for (int i = 0; i < 20; ++i)
    {
        advance(k_ns);
        observe();
    }
    if (tk.quality().state != sync_state::holdover)
    {
        std::fprintf(stderr, "holdover_qual: FAIL expected holdover (state=%u)\n",
                     static_cast<unsigned>(tk.quality().state));
        return 4;
    }
    std::printf("holdover_qual: holdover_entries=%u\n", disc.engine().stats().holdover_entries);

    for (int i = 0; i < 40; ++i)
    {
        advance(k_ns);
        observe();
    }
    if (!growth)
    {
        std::fprintf(stderr, "holdover_qual: FAIL uncertainty did not grow\n");
        return 5;
    }

    for (int i = 0; i < 50; ++i)
    {
        advance(k_ns);
        observe();
    }
    if (tk.quality().state != sync_state::unsynchronised)
    {
        std::fprintf(stderr, "holdover_qual: FAIL expected unsynchronised after expiry\n");
        return 6;
    }
    std::printf("holdover_qual: holdover_expiries=%u\n", disc.engine().stats().holdover_expiries);

    for (int i = 0; i < 60; ++i)
    {
        advance(k_ns);
        deliver(0.0);
        observe();
    }
    if (tk.quality().state != sync_state::synchronised)
    {
        std::fprintf(stderr, "holdover_qual: FAIL recovery did not synchronise\n");
        return 7;
    }

    auto need = [&](sync_state want, std::size_t& i) {
        while (i < transitions.size() && transitions[i] != want)
        {
            ++i;
        }
        if (i >= transitions.size())
        {
            return false;
        }
        ++i;
        return true;
    };
    std::size_t idx = 0;
    const bool seq = need(sync_state::synchronised, idx) && need(sync_state::holdover, idx) &&
                     need(sync_state::unsynchronised, idx) && need(sync_state::synchronised, idx);

    if (!seq || contract_fails != 0)
    {
        std::fprintf(stderr,
                     "holdover_qual: FAIL seq=%d contract_fails=%llu peak_max_error=%lld\n",
                     static_cast<int>(seq), static_cast<unsigned long long>(contract_fails),
                     static_cast<long long>(max_err_peak));
        return 8;
    }

    std::printf(
        "holdover_qual: PASS transitions_ok=1 growth=1 contract_fails=0 peak_max_error=%lld "
        "abs_err=%lld\n",
        static_cast<long long>(max_err_peak),
        static_cast<long long>(std::llabs(realtime_error())));
    return 0;
}
