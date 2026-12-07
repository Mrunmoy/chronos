/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com> */

/**
 * @file posix_clock.h
 * @brief Native C ABI of the Chronos runtime clocks (API mode "native"), usable from C and C++.
 *
 * These functions have Chronos names and never replace the C library. The standard-mode hook
 * libraries (chronos::compat_newlib, chronos::compat_picolibc) implement time(),
 * gettimeofday(), clock_gettime() ... on top of exactly these functions, so native and
 * standard calls in one program (hybrid mode) read the same registered provider.
 *
 * Error convention: every function returns 0 on success or a positive errno value
 * (pthread style). None of them reads or writes errno.
 *   ENOSYS  no clock provider (or, for sleeps, no wait environment) is registered;
 *   EINVAL  unknown or unsupported clock id, malformed timespec, or a value outside the
 *           64-bit nanosecond range (about 1678..2262);
 *   EAGAIN  the clock exists but has no defined value yet (CLOCK_TAI before the TAI-UTC
 *           offset is known);
 *   EPERM   clock_settime without a registered clock writer, or refused by step policy;
 *   EINTR   a sleep was interrupted by the wait environment.
 *
 * Clock ids are the platform's own <time.h> values. Where the C library hides or lacks a
 * constant, CHRONOS_CLOCK_* supplies the value that C library uses (newlib and picolibc only
 * declare CLOCK_MONOTONIC when _POSIX_MONOTONIC_CLOCK is defined; neither defines CLOCK_TAI,
 * for which Chronos uses Linux's value 11, unused by both).
 *
 * Context: thread context only. The timekeeper-backed provider may spin while a writer
 * publishes, so these functions must not be called from an interrupt that can preempt a
 * timekeeper writer.
 */

#pragma once

#include <sys/types.h>
#include <time.h>

struct timeval;

/* ── clock ids ──────────────────────────────────────────────── */

#define CHRONOS_CLOCK_REALTIME CLOCK_REALTIME

#if defined(CLOCK_MONOTONIC)
#define CHRONOS_CLOCK_MONOTONIC CLOCK_MONOTONIC
#elif defined(__NEWLIB__) || defined(__PICOLIBC__)
#define CHRONOS_CLOCK_MONOTONIC ((clockid_t)4) /* newlib/picolibc <time.h> value */
#else
#error "CLOCK_MONOTONIC is not available from <time.h>"
#endif

#if defined(CLOCK_MONOTONIC_RAW)
#define CHRONOS_CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC_RAW
#elif defined(__NEWLIB__) || defined(__PICOLIBC__)
#define CHRONOS_CLOCK_MONOTONIC_RAW ((clockid_t)5)
#endif

#if defined(CLOCK_BOOTTIME)
#define CHRONOS_CLOCK_BOOTTIME CLOCK_BOOTTIME
#elif defined(__NEWLIB__) || defined(__PICOLIBC__)
#define CHRONOS_CLOCK_BOOTTIME ((clockid_t)7)
#endif

#if defined(CLOCK_TAI)
#define CHRONOS_CLOCK_TAI CLOCK_TAI
#else
#define CHRONOS_CLOCK_TAI ((clockid_t)11) /* Chronos-local; Linux value */
#endif

#if defined(TIMER_ABSTIME)
#define CHRONOS_TIMER_ABSTIME TIMER_ABSTIME
#else
#define CHRONOS_TIMER_ABSTIME 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ── reading ────────────────────────────────────────────────── */

/** @brief clock_gettime() semantics: CLOCK_REALTIME, CLOCK_MONOTONIC, CLOCK_MONOTONIC_RAW,
 *         CLOCK_BOOTTIME and CLOCK_TAI. CPU-time clocks are not supported (EINVAL). */
int chronos_clock_gettime(clockid_t clock, struct timespec* ts);

/** @brief Resolution of @p clock as reported by the provider. @p res may be NULL. */
int chronos_clock_getres(clockid_t clock, struct timespec* res);

/** @brief Realtime with microsecond resolution, truncated toward the past. */
int chronos_gettimeofday(struct timeval* tv);

/** @brief Realtime in whole seconds, truncated toward the past. */
int chronos_time(time_t* out);

/* ── setting ────────────────────────────────────────────────── */

/** @brief Set CLOCK_REALTIME through the registered clock writer (EPERM without one).
 *         Monotonic clocks cannot be set (EINVAL), matching POSIX. Negative times are
 *         rejected (EINVAL). */
int chronos_clock_settime(clockid_t clock, const struct timespec* ts);

/* ── sleeping (registered wait environment required) ────────── */

/** @brief Sleep for @p req on the monotonic clock. On EINTR, @p rem (if not NULL) receives
 *         the unslept time. */
int chronos_nanosleep(const struct timespec* req, struct timespec* rem);

/**
 * @brief clock_nanosleep() semantics for CLOCK_MONOTONIC, CLOCK_MONOTONIC_RAW,
 *        CLOCK_BOOTTIME, CLOCK_REALTIME and CLOCK_TAI.
 *
 * Relative sleeps measure the interval on the monotonic clock whatever @p clock is. Absolute
 * sleeps on a clock other than CLOCK_MONOTONIC are converted to a monotonic deadline and
 * re-checked against @p clock after every wake; a realtime step made while the caller is
 * suspended therefore takes effect at the next wake, not immediately (at most 16 re-checks,
 * then EINTR).
 */
int chronos_clock_nanosleep(clockid_t clock, int flags, const struct timespec* req,
                            struct timespec* rem);

#ifdef __cplusplus
}
#endif
