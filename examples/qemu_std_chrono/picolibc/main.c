/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

/* picolibc variant of the acceptance demo, in C (no libstdc++ is built against picolibc in
 * this toolchain). Time is read only with time(), gettimeofday(), clock_gettime() and
 * nanosleep(); the board_* calls are the test controls and console. */

#include "board/board_c.h"

#include <errno.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>

#define NS_PER_S 1000000000LL
#define EPOCH_2030 1893456000LL

static int failures;

static void check(int ok, const char* name)
{
    board_console_write(ok ? "CHECK PASS " : "CHECK FAIL ");
    board_console_write(name);
    board_console_write("\n");
    if (!ok)
    {
        ++failures;
    }
}

static void value(const char* name, long long v)
{
    board_console_write("  ");
    board_console_write(name);
    board_console_write(" = ");
    board_console_int(v);
    board_console_write("\n");
}

static long long posix_ns(clockid_t clock)
{
    struct timespec ts;
    if (clock_gettime(clock, &ts) != 0)
    {
        return INT64_MIN;
    }
    return (long long)ts.tv_sec * NS_PER_S + ts.tv_nsec;
}

int main(void)
{
    board_console_write("qemu_std_chrono_picolibc: picolibc time APIs served by Chronos\n");

    time_t t = time(NULL);
    struct timeval tv;
    int rc = gettimeofday(&tv, NULL);
    value("time(NULL)", (long long)t);
    value("CLOCK_MONOTONIC ns", posix_ns(CLOCK_MONOTONIC));
    check(rc == 0 && t >= 0 && t < 10 && tv.tv_sec < 10, "boot_time_is_chronos_epoch_not_host_time");

    check(board_set_realtime_ns(EPOCH_2030 * NS_PER_S) == 0, "set_realtime_accepted");
    t = time(NULL);
    rc = gettimeofday(&tv, NULL);
    const long long rt = posix_ns(CLOCK_REALTIME);
    value("time(NULL)", (long long)t);
    value("gettimeofday tv_sec", (long long)tv.tv_sec);
    value("CLOCK_REALTIME ns", rt);
    check(t >= EPOCH_2030 && t <= EPOCH_2030 + 1, "time_reports_2030_epoch");
    check(rc == 0 && tv.tv_sec >= EPOCH_2030 && tv.tv_sec <= EPOCH_2030 + 1, "gettimeofday_reports_2030_epoch");
    check(rt / NS_PER_S >= EPOCH_2030 && rt / NS_PER_S <= EPOCH_2030 + 1, "clock_gettime_realtime_2030");

    const struct timespec req = {0, 250000000};
    const long long m0 = posix_ns(CLOCK_MONOTONIC);
    rc = nanosleep(&req, NULL);
    const long long m1 = posix_ns(CLOCK_MONOTONIC);
    value("nanosleep elapsed ns", m1 - m0);
    check(rc == 0 && m1 - m0 >= 250000000 && m1 - m0 <= 260000000, "nanosleep_waits_on_chronos_monotonic");

    const long long mono_before = posix_ns(CLOCK_MONOTONIC);
    const time_t t_before = time(NULL);
    check(board_step_realtime_ns(-3600 * NS_PER_S) == 0, "step_back_accepted");
    const long long mono_after = posix_ns(CLOCK_MONOTONIC);
    const time_t t_after = time(NULL);
    value("time() delta s", (long long)(t_after - t_before));
    check(mono_after >= mono_before && mono_after - mono_before < 1000000, "monotonic_unaffected_by_backward_step");
    check(t_after - t_before >= -3601 && t_after - t_before <= -3599, "time_observes_backward_step");

    struct timespec ts = {EPOCH_2030, 0};
    errno = 0;
    check(clock_settime(CLOCK_MONOTONIC, &ts) == -1 && errno == EINVAL, "clock_settime_monotonic_rejected_einval");

    value("stack high-water bytes", board_stack_used_bytes());
    board_console_write(failures == 0 ? "RESULT PASS\n" : "RESULT FAIL\n");
    board_console_write("DONE\n");
    return failures;
}
