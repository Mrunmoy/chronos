// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// picolibc hook: picolibc's time() calls gettimeofday() directly and libc.a does not define
// gettimeofday (libsemihost.a does, from semihosting SYS_TIME). This definition replaces it.

#include "chronos/compat/posix_clock.h"

#include <errno.h>
#include <sys/time.h>

extern "C" int gettimeofday(struct timeval* __restrict tv, void* __restrict tz)
{
    if (tz != nullptr)
    {
        auto* zone = static_cast<struct timezone*>(tz);
        zone->tz_minuteswest = 0;
        zone->tz_dsttime = 0;
    }
    if (tv == nullptr)
    {
        return 0;
    }
    const int e = chronos_gettimeofday(tv);
    if (e != 0)
    {
        tv->tv_sec = 0;
        tv->tv_usec = 0;
        errno = e;
        return -1;
    }
    return 0;
}
