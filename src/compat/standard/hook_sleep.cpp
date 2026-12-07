// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// nanosleep(), clock_nanosleep(), sleep() and usleep() on the registered wait environment.
// Neither newlib's libc.a nor picolibc's defines any of them; libstdc++'s
// std::this_thread::__sleep_for (behind this_thread::sleep_for on this target, where
// _GLIBCXX_USE_NANOSLEEP is undefined) calls sleep() and usleep().
//
// Without a registered wait environment nothing is slept: nanosleep/usleep fail with ENOSYS,
// clock_nanosleep returns ENOSYS and sleep() returns its argument (all of it unslept).

#include "chronos/compat/clock_api.hpp"
#include "chronos/compat/posix_clock.h"

#include <errno.h>
#include <time.h>
#include <unistd.h>

extern "C" int nanosleep(const struct timespec* rqtp, struct timespec* rmtp)
{
    const int e = chronos_nanosleep(rqtp, rmtp);
    if (e == 0)
    {
        return 0;
    }
    errno = e;
    return -1;
}

// POSIX: clock_nanosleep returns the error number and leaves errno alone.
extern "C" int clock_nanosleep(clockid_t clock_id, int flags, const struct timespec* rqtp,
                               struct timespec* rmtp)
{
    return chronos_clock_nanosleep(clock_id, flags, rqtp, rmtp);
}

extern "C" int usleep(useconds_t useconds)
{
    const chronos::errc e = chronos::compat::sleep_for(
        chronos::microseconds{static_cast<int64_t>(useconds)}, nullptr);
    if (e == chronos::errc::ok)
    {
        return 0;
    }
    errno = chronos::compat::to_errno(e);
    return -1;
}

extern "C" unsigned sleep(unsigned seconds)
{
    chronos::nanoseconds left{0};
    const chronos::errc e =
        chronos::compat::sleep_for(chronos::seconds{static_cast<int64_t>(seconds)}, &left);
    if (e == chronos::errc::ok)
    {
        return 0U;
    }
    if (e != chronos::errc::cancelled)
    {
        return seconds;
    }
    // Unslept time rounded up so a caller looping on the result never under-sleeps.
    const int64_t s = (left.count() + 999'999'999) / 1'000'000'000;
    return static_cast<unsigned>(s);
}
