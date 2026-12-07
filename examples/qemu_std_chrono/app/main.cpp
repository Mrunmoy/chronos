// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Mission section 19 acceptance application. Time is read only through standard interfaces:
// std::chrono::steady_clock::now(), std::chrono::system_clock::now(), std::time(nullptr),
// clock_gettime(), clock_settime(), clock_getres(), nanosleep() and
// std::this_thread::sleep_for(). The board.hpp calls are the test controls that steer the
// Chronos timekeeper (set/step realtime, change frequency) and the console/measurements.

#include "board/board.hpp"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <thread>
#include <time.h>

namespace
{

using namespace std::chrono;
using board::console_int;
using board::console_write;

constexpr int64_t k_ns_per_s = 1'000'000'000;
constexpr int64_t k_epoch_2030 = 1'893'456'000; // 2030-01-01T00:00:00Z

int g_failures = 0;

void check(bool ok, const char* name)
{
    console_write(ok ? "CHECK PASS " : "CHECK FAIL ");
    console_write(name);
    console_write("\n");
    if (!ok)
    {
        ++g_failures;
    }
}

void value(const char* name, int64_t v)
{
    console_write("  ");
    console_write(name);
    console_write(" = ");
    console_int(v);
    console_write("\n");
}

int64_t posix_ns(clockid_t clock)
{
    timespec ts{};
    if (clock_gettime(clock, &ts) != 0)
    {
        return INT64_MIN;
    }
    return static_cast<int64_t>(ts.tv_sec) * k_ns_per_s + ts.tv_nsec;
}

int64_t ns(steady_clock::time_point t)
{
    return duration_cast<nanoseconds>(t.time_since_epoch()).count();
}

int64_t ns(system_clock::time_point t)
{
    return duration_cast<nanoseconds>(t.time_since_epoch()).count();
}

void put2(unsigned v)
{
    if (v < 10U)
    {
        console_write("0");
    }
    console_int(v);
}

// Calendar formatting with the standard C++20 calendar types (header-only, no allocation).
year_month_day print_utc(const char* label, system_clock::time_point tp)
{
    const auto day = floor<days>(tp);
    const year_month_day ymd{day};
    const hh_mm_ss<milliseconds> hms{floor<milliseconds>(tp - day)};
    console_write("  ");
    console_write(label);
    console_write(" = ");
    console_int(static_cast<int>(ymd.year()));
    console_write("-");
    put2(static_cast<unsigned>(ymd.month()));
    console_write("-");
    put2(static_cast<unsigned>(ymd.day()));
    console_write("T");
    put2(static_cast<unsigned>(hms.hours().count()));
    console_write(":");
    put2(static_cast<unsigned>(hms.minutes().count()));
    console_write(":");
    put2(static_cast<unsigned>(hms.seconds().count()));
    console_write("Z\n");
    return ymd;
}

bool within(int64_t v, int64_t lo, int64_t hi)
{
    return v >= lo && v <= hi;
}

void boot_reads_chronos_epoch()
{
    console_write("[1] boot: realtime not yet set, Chronos starts it at the Unix epoch\n");
    const std::time_t t = std::time(nullptr);
    const auto sys = system_clock::now();
    const auto steady = steady_clock::now();
    const int64_t mono = posix_ns(CLOCK_MONOTONIC);
    const int64_t rt = posix_ns(CLOCK_REALTIME);
    value("std::time(nullptr)", t);
    value("system_clock::now() ns", ns(sys));
    value("steady_clock::now() ns", ns(steady));
    value("CLOCK_MONOTONIC ns", mono);
    value("CLOCK_REALTIME ns", rt);
    // A host clock would read about 1.7e9 s here.
    check(t >= 0 && t < 10, "boot_time_is_chronos_epoch_not_host_time");
    check(within(mono - ns(steady), 0, 1'000'000), "steady_clock_is_chronos_clock_monotonic");
    check(within(rt - ns(sys), 0, 1'000'000), "system_clock_is_chronos_clock_realtime");
}

void realtime_set_to_2030()
{
    console_write("[2] timekeeper.set_realtime(2030-01-01T00:00:00Z)\n");
    check(board::set_realtime_ns(k_epoch_2030 * k_ns_per_s) == 0, "set_realtime_accepted");
    const std::time_t t = std::time(nullptr);
    const auto sys = system_clock::now();
    const int64_t rt = posix_ns(CLOCK_REALTIME);
    value("std::time(nullptr)", t);
    value("CLOCK_REALTIME ns", rt);
    const year_month_day ymd = print_utc("system_clock::now()", sys);
    check(within(t, k_epoch_2030, k_epoch_2030 + 1), "time_reports_2030_epoch");
    check(ymd == year{2030} / January / 1, "system_clock_calendar_is_2030_01_01");
    check(within(rt / k_ns_per_s, k_epoch_2030, k_epoch_2030 + 1), "clock_gettime_realtime_2030");
}

void sleep_uses_chronos_wait()
{
    console_write("[3] std::this_thread::sleep_for(1500ms) and nanosleep(250ms)\n");
    const auto s0 = steady_clock::now();
    const auto sys0 = system_clock::now();
    std::this_thread::sleep_for(milliseconds{1500});
    const auto s1 = steady_clock::now();
    const auto sys1 = system_clock::now();
    value("steady elapsed ns", ns(s1) - ns(s0));
    value("system elapsed ns", ns(sys1) - ns(sys0));
    check(within(ns(s1) - ns(s0), 1'500'000'000, 1'510'000'000), "sleep_for_waits_on_chronos_monotonic");
    check(within((ns(sys1) - ns(sys0)) - (ns(s1) - ns(s0)), -20'000, 20'000),
          "system_clock_advances_with_monotonic");

    const timespec req{0, 250'000'000};
    const int64_t m0 = posix_ns(CLOCK_MONOTONIC);
    const int rc = nanosleep(&req, nullptr);
    const int64_t m1 = posix_ns(CLOCK_MONOTONIC);
    value("nanosleep elapsed ns", m1 - m0);
    check(rc == 0 && within(m1 - m0, 250'000'000, 260'000'000), "nanosleep_waits_on_chronos_monotonic");
}

void realtime_steps_keep_steady_monotonic()
{
    console_write("[4] timekeeper.step_realtime(-1 h) then (+1 day)\n");
    struct sample
    {
        int64_t steady;
        int64_t mono;
        int64_t sys;
        std::time_t t;
    };
    auto take = [] {
        return sample{ns(steady_clock::now()), posix_ns(CLOCK_MONOTONIC), ns(system_clock::now()),
                      std::time(nullptr)};
    };

    const sample a = take();
    check(board::step_realtime_ns(-3600 * k_ns_per_s) == 0, "step_back_accepted");
    const sample b = take();
    value("system_clock delta ns", b.sys - a.sys);
    value("steady_clock delta ns", b.steady - a.steady);
    print_utc("system_clock::now()", system_clock::now());
    check(b.steady >= a.steady && b.mono >= a.mono, "steady_clock_monotonic_across_backward_step");
    check(within(b.steady - a.steady, 0, 1'000'000), "steady_clock_unaffected_by_backward_step");
    check(within(b.sys - a.sys, -3600 * k_ns_per_s, -3600 * k_ns_per_s + 1'000'000),
          "system_clock_observes_backward_step");
    check(within(b.t - a.t, -3601, -3599), "time_observes_backward_step");

    check(board::step_realtime_ns(86'400 * k_ns_per_s) == 0, "step_forward_accepted");
    const sample c = take();
    print_utc("system_clock::now()", system_clock::now());
    check(c.steady >= b.steady && within(c.steady - b.steady, 0, 1'000'000),
          "steady_clock_unaffected_by_forward_step");
    check(within(c.sys - b.sys, 86'400 * k_ns_per_s, 86'400 * k_ns_per_s + 1'000'000),
          "system_clock_observes_forward_step");
}

void frequency_change_changes_rate()
{
    console_write("[5] timekeeper.set_frequency(+50000 ppm), sleep_for(2s)\n");
    const int64_t raw0 = posix_ns(CLOCK_MONOTONIC_RAW);
    const int64_t s0 = ns(steady_clock::now());
    const int64_t sys0 = ns(system_clock::now());
    check(board::set_frequency_ppm(50'000) == 0, "set_frequency_accepted");
    std::this_thread::sleep_for(seconds{2});
    const int64_t raw1 = posix_ns(CLOCK_MONOTONIC_RAW);
    const int64_t s1 = ns(steady_clock::now());
    const int64_t sys1 = ns(system_clock::now());
    check(board::set_frequency_ppm(0) == 0, "set_frequency_restored");

    const int64_t raw = raw1 - raw0;
    const int64_t ppm_steady = ((s1 - s0) - raw) * 1'000'000 / raw;
    const int64_t ppm_system = ((sys1 - sys0) - raw) * 1'000'000 / raw;
    value("CLOCK_MONOTONIC_RAW elapsed ns", raw);
    value("steady_clock elapsed ns", s1 - s0);
    value("steady_clock rate vs raw ppm", ppm_steady);
    value("system_clock rate vs raw ppm", ppm_system);
    check(within(ppm_steady, 49'990, 50'010), "steady_clock_runs_at_adjusted_rate");
    check(within(ppm_system, 49'990, 50'010), "system_clock_runs_at_adjusted_rate");
}

void posix_set_and_resolution()
{
    console_write("[6] clock_settime / clock_getres through the C library\n");
    const timespec next_year{k_epoch_2030 + 365 * 86'400, 0};
    const int rc = clock_settime(CLOCK_REALTIME, &next_year);
    const std::time_t t = std::time(nullptr);
    value("std::time(nullptr)", t);
    print_utc("system_clock::now()", system_clock::now());
    check(rc == 0 && within(t, next_year.tv_sec, next_year.tv_sec + 1), "clock_settime_realtime_reaches_chronos");

    errno = 0;
    const int rc_mono = clock_settime(CLOCK_MONOTONIC, &next_year);
    check(rc_mono == -1 && errno == EINVAL, "clock_settime_monotonic_rejected_einval");

    timespec res{};
    check(clock_getres(CLOCK_MONOTONIC, &res) == 0 && res.tv_sec == 0 && res.tv_nsec == 40,
          "clock_getres_reports_25mhz_counter");
}

void resources()
{
    console_write("[7] resources\n");
    const board::resources r = board::measure();
    value("stack size bytes", r.stack_size_bytes);
    value("stack high-water bytes", r.stack_used_bytes);
    value("_sbrk calls", r.sbrk_calls);
    value("timekeeper updates", r.timekeeper_updates);
    value("clockevent interrupts", r.clockevent_irqs);
    check(r.sbrk_calls == 0U, "no_heap_used");
    check(r.stack_used_bytes < r.stack_size_bytes, "stack_within_bounds");
    check(r.clockevent_irqs > 0U, "sleeps_woken_by_chronos_clockevent");
}

} // namespace

int main()
{
    console_write("qemu_std_chrono: standard C/C++ time APIs served by Chronos\n");
    boot_reads_chronos_epoch();
    realtime_set_to_2030();
    sleep_uses_chronos_wait();
    realtime_steps_keep_steady_monotonic();
    frequency_change_changes_rate();
    posix_set_and_resolution();
    resources();
    if (g_failures == 0)
    {
        console_write("RESULT PASS\n");
    }
    else
    {
        console_write("RESULT FAIL ");
        console_int(g_failures);
        console_write("\n");
    }
    console_write("DONE\n");
    return g_failures;
}
