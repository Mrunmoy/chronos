// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// newlib system-call hook behind time(), gettimeofday() and (through gettimeofday)
// libstdc++'s std::chrono::system_clock::now():
//   time() -> _gettimeofday_r(_REENT, ...) -> _gettimeofday()
//   gettimeofday() -> _gettimeofday_r() -> _gettimeofday()
// newlib itself does not define _gettimeofday; libnosys (ENOSYS stub) and librdimon
// (semihosting) do. Linking this object first makes those archive members unused.

#include "chronos/compat/posix_clock.h"

#include <cerrno>
#include <sys/time.h>

extern "C" int _gettimeofday(struct timeval* tv, void* tz)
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
        // libstdc++'s system_clock::now() ignores the return value; it must still read a
        // defined value (the epoch), never stack garbage.
        tv->tv_sec = 0;
        tv->tv_usec = 0;
        errno = e;
        return -1;
    }
    return 0;
}
