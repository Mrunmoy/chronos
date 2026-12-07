/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

/**
 * @file posix_timer.h
 * @brief Native C ABI of POSIX per-process timers (timer_create() family) on chronos::timers.
 *
 * Chronos names, never replacing the C library, with the conventions of posix_clock.h: every
 * function returns 0 or a positive errno value and never touches errno.
 *
 * Mapping (see chronos/timers/timer_queue.hpp, "Intended POSIX mapping"):
 *   chronos_timer_create     timer_queue::create(), periodic policy coalesce;
 *   chronos_timer_settime    it_value zero: cancel(); relative: arm_after() on the monotonic
 *                            clock (CLOCK_REALTIME too: POSIX clock_settime() leaves relative
 *                            timers unaffected); TIMER_ABSTIME: arm_at() for CLOCK_MONOTONIC,
 *                            arm_at_realtime() for CLOCK_REALTIME;
 *   chronos_timer_gettime    status(): it_value = next expiry - now (>= 1 ns while armed);
 *   chronos_timer_getoverrun status().last_overrun clamped to CHRONOS_DELAYTIMER_MAX;
 *   chronos_timer_delete     destroy().
 * Sources: POSIX.1-2024 XSH timer_create, timer_settime, timer_getoverrun, timer_delete.
 *
 * Deliberate restrictions (no signals in Chronos):
 *   - Notification is CHRONOS_SIGEV_NONE (expiry only observable through gettime/overrun) or
 *     CHRONOS_SIGEV_CALLBACK, which calls a function with a user pointer like SIGEV_THREAD,
 *     but synchronously in the context that dispatches the timer queue (see
 *     chronos::compat::posix_timer_pool), never in an interrupt. A NULL sigevent (POSIX:
 *     SIGEV_SIGNAL with SIGALRM) and every signal-based notification are EINVAL.
 *   - Clocks: CLOCK_REALTIME and CLOCK_MONOTONIC. Other clock ids are EINVAL.
 *   - The timer pool is bounded and registered by the integrator; when it is exhausted
 *     chronos_timer_create fails with EAGAIN.
 *
 * Errors:
 *   ENOSYS  no timer pool is registered (or, where the current time is needed, no clock
 *           provider);
 *   EINVAL  unknown/deleted timer id, unsupported clock or notification, NULL required
 *           pointer, tv_nsec outside [0, 1e9), a negative value, or a deadline outside the
 *           64-bit nanosecond range;
 *   EAGAIN  every timer of the pool is in use.
 *
 * Context: thread context only (the pool's lock decides; the clock provider may spin).
 */

#pragma once

#include "chronos/compat/posix_clock.h"

#include <limits.h>
#include <stdint.h>
#include <time.h>

/* ── constants ─────────────────────────────────────────────── */

/** Notification kinds for chronos_sigevent::sigev_notify. */
#define CHRONOS_SIGEV_NONE 1
#define CHRONOS_SIGEV_CALLBACK 2

/** Upper bound of chronos_timer_getoverrun(); the C library's DELAYTIMER_MAX when it has
 *  one (glibc: INT_MAX), else INT_MAX. */
#if defined(DELAYTIMER_MAX)
#define CHRONOS_DELAYTIMER_MAX DELAYTIMER_MAX
#else
#define CHRONOS_DELAYTIMER_MAX INT_MAX
#endif

/* ── types ─────────────────────────────────────────────────── */

/** Timer id: pool slot (low 8 bits) and a 24-bit generation. A deleted id stays invalid until
 *  its slot has been reused 2^24 times. */
typedef uint32_t chronos_timer_t;

/** Notification function of CHRONOS_SIGEV_CALLBACK; receives sigev_value. */
typedef void (*chronos_timer_notify_fn)(void* value);

/** Subset of struct sigevent that Chronos supports. */
struct chronos_sigevent
{
    int sigev_notify;                              /**< CHRONOS_SIGEV_NONE or _CALLBACK. */
    chronos_timer_notify_fn sigev_notify_function; /**< Required for _CALLBACK. */
    void* sigev_value;                             /**< Passed to the function. */
};

/** Same layout and meaning as POSIX struct itimerspec. */
struct chronos_itimerspec
{
    struct timespec it_interval; /**< Period; zero for a one-shot timer. */
    struct timespec it_value;    /**< First expiry; zero disarms. */
};

#ifdef __cplusplus
extern "C" {
#endif

/** @brief timer_create(): new disarmed timer on @p clock. */
int chronos_timer_create(clockid_t clock, const struct chronos_sigevent* sev,
                         chronos_timer_t* timerid);

/**
 * @brief timer_settime(): arm, re-arm or (it_value zero) disarm. @p flags may contain
 *        CHRONOS_TIMER_ABSTIME. @p ovalue (may be NULL) receives the setting replaced.
 *
 * An absolute deadline already in the past expires at the next dispatch. Absolute
 * CLOCK_REALTIME timers follow realtime steps once the integrator resynchronises the pool's
 * queue (timers::sync_realtime() or tickless_service does it on every service call).
 */
int chronos_timer_settime(chronos_timer_t timerid, int flags,
                          const struct chronos_itimerspec* value,
                          struct chronos_itimerspec* ovalue);

/** @brief timer_gettime(): remaining time and period; zero it_value when disarmed. */
int chronos_timer_gettime(chronos_timer_t timerid, struct chronos_itimerspec* value);

/** @brief timer_getoverrun(): extra expirations folded into the last delivered expiry
 *         (0..CHRONOS_DELAYTIMER_MAX), written to @p overrun. */
int chronos_timer_getoverrun(chronos_timer_t timerid, int* overrun);

/**
 * @brief timer_delete(): disarm and free. A notification function already running when
 *        this returns is not waited for; its sigev_value must stay valid until it returns.
 */
int chronos_timer_delete(chronos_timer_t timerid);

#ifdef __cplusplus
}
#endif
