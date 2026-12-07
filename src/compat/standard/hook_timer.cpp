// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Standard-mode POSIX timer_* hooks for newlib / picolibc. Declared under _POSIX_TIMERS;
// neither C library provides definitions for bare metal, so these are the implementations.
// They forward to chronos_timer_* . Notification is SIGEV_NONE only: Chronos has no signals,
// and newlib's sigevent only exposes sigev_notify_function when _POSIX_THREADS is defined.
// Callback notification remains available through the native chronos_timer_* API.

#include "chronos/compat/posix_timer.h"

#include <errno.h>
#include <signal.h>
#include <stdint.h>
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

// newlib/picolibc: timer_t is unsigned long. Store the chronos_timer_t bit pattern directly.
[[nodiscard]] chronos_timer_t from_timer_t(timer_t id) noexcept
{
    return static_cast<chronos_timer_t>(id);
}

[[nodiscard]] timer_t to_timer_t(chronos_timer_t id) noexcept
{
    return static_cast<timer_t>(id);
}

[[nodiscard]] int map_sigevent(const struct sigevent* evp, chronos_sigevent& out) noexcept
{
    // NULL means SIGEV_SIGNAL + SIGALRM (POSIX); Chronos has no signals.
    if (evp == nullptr || evp->sigev_notify != SIGEV_NONE)
    {
        return EINVAL;
    }
    out = chronos_sigevent{CHRONOS_SIGEV_NONE, nullptr, nullptr};
    return 0;
}

void to_chronos_itimerspec(const struct itimerspec& in, chronos_itimerspec& out) noexcept
{
    out.it_interval = in.it_interval;
    out.it_value = in.it_value;
}

void from_chronos_itimerspec(const chronos_itimerspec& in, struct itimerspec& out) noexcept
{
    out.it_interval = in.it_interval;
    out.it_value = in.it_value;
}

} // namespace

extern "C" int timer_create(clockid_t clock_id, struct sigevent* __restrict evp,
                            timer_t* __restrict timerid)
{
    if (timerid == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    chronos_sigevent sev{};
    const int map = map_sigevent(evp, sev);
    if (map != 0)
    {
        errno = map;
        return -1;
    }
    chronos_timer_t id = 0;
    const int e = chronos_timer_create(clock_id, &sev, &id);
    if (e != 0)
    {
        return posix_result(e);
    }
    *timerid = to_timer_t(id);
    return 0;
}

extern "C" int timer_delete(timer_t timerid)
{
    return posix_result(chronos_timer_delete(from_timer_t(timerid)));
}

extern "C" int timer_settime(timer_t timerid, int flags,
                             const struct itimerspec* __restrict value,
                             struct itimerspec* __restrict ovalue)
{
    if (value == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    chronos_itimerspec in{};
    to_chronos_itimerspec(*value, in);
    chronos_itimerspec out{};
    chronos_itimerspec* outp = ovalue != nullptr ? &out : nullptr;
    const int e = chronos_timer_settime(from_timer_t(timerid), flags, &in, outp);
    if (e == 0 && ovalue != nullptr)
    {
        from_chronos_itimerspec(out, *ovalue);
    }
    return posix_result(e);
}

extern "C" int timer_gettime(timer_t timerid, struct itimerspec* value)
{
    if (value == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    chronos_itimerspec out{};
    const int e = chronos_timer_gettime(from_timer_t(timerid), &out);
    if (e == 0)
    {
        from_chronos_itimerspec(out, *value);
    }
    return posix_result(e);
}

extern "C" int timer_getoverrun(timer_t timerid)
{
    int overrun = 0;
    const int e = chronos_timer_getoverrun(from_timer_t(timerid), &overrun);
    if (e != 0)
    {
        errno = e;
        return -1;
    }
    return overrun;
}
