// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// One application source, two deployments, no #ifdef:
// * host Linux: built against the normal C library and libstdc++ (Chronos is not linked);
// * MPS2 firmware: the same file, linked with chronos::compat_newlib and the MPS2 board, where
//   every call below is answered by the Chronos timekeeper.

#include <chrono>
#include <cstdio>
#include <ctime>
#include <thread>
#include <time.h>

namespace
{

long long ns_of(const timespec& ts)
{
    return static_cast<long long>(ts.tv_sec) * 1'000'000'000LL + ts.tv_nsec;
}

} // namespace

int main()
{
    using namespace std::chrono;

    const auto steady_start = steady_clock::now();
    timespec mono_start{};
    timespec real{};
    const bool posix_ok = clock_gettime(CLOCK_MONOTONIC, &mono_start) == 0 &&
                          clock_gettime(CLOCK_REALTIME, &real) == 0;
    const std::time_t now = std::time(nullptr);
    const auto sys = system_clock::now();

    const auto day = floor<days>(sys);
    const year_month_day ymd{day};
    const hh_mm_ss<seconds> hms{floor<seconds>(sys - day)};
    std::printf("portable_clock: system_clock %04d-%02u-%02uT%02d:%02d:%02dZ\n",
                static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()),
                static_cast<unsigned>(ymd.day()), static_cast<int>(hms.hours().count()),
                static_cast<int>(hms.minutes().count()), static_cast<int>(hms.seconds().count()));
    // %ld rather than %lld: newlib-nano's printf has no long long conversions.
    std::printf("portable_clock: time() %ld, CLOCK_REALTIME %ld.%09ld s\n", static_cast<long>(now),
                static_cast<long>(real.tv_sec), static_cast<long>(real.tv_nsec));

    std::this_thread::sleep_for(milliseconds{100});

    timespec mono_end{};
    const bool mono_ok = clock_gettime(CLOCK_MONOTONIC, &mono_end) == 0;
    const long long steady_ms =
        static_cast<long long>(duration_cast<milliseconds>(steady_clock::now() - steady_start).count());
    const long long mono_ms = (ns_of(mono_end) - ns_of(mono_start)) / 1'000'000LL;
    std::printf("portable_clock: sleep_for(100ms) took %ld ms steady, %ld ms CLOCK_MONOTONIC\n",
                static_cast<long>(steady_ms), static_cast<long>(mono_ms));

    // Consistency only: the same rules hold whichever implementation answers.
    const long long sys_s = static_cast<long long>(floor<seconds>(sys).time_since_epoch().count());
    const bool ok = posix_ok && mono_ok && steady_ms >= 100 && mono_ms >= 100 &&
                    sys_s - static_cast<long long>(now) <= 1 &&
                    static_cast<long long>(now) - sys_s <= 1 &&
                    ns_of(real) / 1'000'000'000LL - static_cast<long long>(now) <= 1;
    std::printf("portable_clock: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
