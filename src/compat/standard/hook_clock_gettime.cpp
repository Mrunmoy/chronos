// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// POSIX clock_gettime()/clock_getres()/clock_settime(). newlib and picolibc for arm-none-eabi
// declare them only under _POSIX_TIMERS and define none of them, so these are the
// definitions. -1 and errno on failure, as POSIX specifies.

#include "chronos/compat/posix_clock.h"

#include <errno.h>
#include <time.h>

namespace
{

int posix_result(int e)
{
    if (e == 0)
    {
        return 0;
    }
    errno = e;
    return -1;
}

} // namespace

extern "C" int clock_gettime(clockid_t clock_id, struct timespec* tp)
{
    return posix_result(chronos_clock_gettime(clock_id, tp));
}

extern "C" int clock_getres(clockid_t clock_id, struct timespec* res)
{
    return posix_result(chronos_clock_getres(clock_id, res));
}

extern "C" int clock_settime(clockid_t clock_id, const struct timespec* tp)
{
    return posix_result(chronos_clock_settime(clock_id, tp));
}
