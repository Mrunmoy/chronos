// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Stamp simulated DAQ samples with monotonic + realtime domains.

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>

#include <array>
#include <cstdio>

int main()
{
    chronos::examples::sim_counter counter;
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    (void)tk.init();
    (void)tk.set_realtime(chronos::realtime_time{chronos::nanoseconds{1'700'000'000'000'000'000LL}});
    struct sample
    {
        int32_t adc;
        int64_t mono_ns;
        int64_t real_ns;
    };
    std::array<sample, 4> buf{};
    for (std::size_t i = 0; i < buf.size(); ++i)
    {
        counter.advance(1000); // 1 ms
        tk.update();
        buf[i] = {static_cast<int32_t>(1000 + i),
                  tk.monotonic_now().time_since_epoch().count(),
                  tk.realtime_now().time_since_epoch().count()};
    }
    bool ok = true;
    for (std::size_t i = 1; i < buf.size(); ++i)
    {
        ok = ok && (buf[i].mono_ns > buf[i - 1].mono_ns) &&
             (buf[i].real_ns > buf[i - 1].real_ns);
    }
    std::printf("daq_timestamp: samples=%zu last_mono=%lld\n", buf.size(),
                static_cast<long long>(buf.back().mono_ns));
    std::printf("daq_timestamp: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
