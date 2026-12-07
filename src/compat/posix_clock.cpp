// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/compat/posix_clock.h"

#include "chronos/compat/clock_api.hpp"
#include "chronos/compat/registry.hpp"
#include "chronos/core/arithmetic.hpp"
#include "chronos/core/detail/civil.hpp"

#include <sys/time.h>

#include <cerrno>
#include <cstdint>

namespace chronos::compat
{

// ── file-local ──────────────────────────────────────────────────

namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;
constexpr int64_t k_ns_per_us = 1'000;

using core::detail::floor_div;
using core::detail::floor_mod;

void to_timespec(nanoseconds ns, timespec& ts) noexcept
{
    const int64_t s = floor_div(ns.count(), k_ns_per_s);
    ts.tv_sec = static_cast<time_t>(s);
    // floor_mod avoids the INT64_MIN overflow of reconstructing the remainder by multiply.
    ts.tv_nsec = static_cast<long>(floor_mod(ns.count(), k_ns_per_s));
}

// Rejects tv_nsec outside [0, 1e9) and values beyond the int64 nanosecond range.
[[nodiscard]] result<nanoseconds> from_timespec(const timespec& ts) noexcept
{
    if (ts.tv_nsec < 0 || ts.tv_nsec >= k_ns_per_s)
    {
        return errc::invalid_argument;
    }
    int64_t ns = 0;
    if (core::mul_overflows(static_cast<int64_t>(ts.tv_sec), k_ns_per_s, ns) ||
        core::add_overflows(ns, static_cast<int64_t>(ts.tv_nsec), ns))
    {
        return errc::invalid_argument;
    }
    return nanoseconds{ns};
}

[[nodiscard]] bool is_monotonic_domain(clock_id id) noexcept
{
    return id == clock_id::monotonic || id == clock_id::raw_monotonic || id == clock_id::boottime;
}

// One wait loop for every sleep: convert the remaining distance on @p id into a monotonic
// deadline, wait, and re-check @p id after each wake (it may have been stepped or slewed).
[[nodiscard]] errc wait_on(clock_id id, nanoseconds deadline) noexcept
{
    const clock_provider* provider = registered_clock_provider();
    wait_environment* env = registered_wait_environment();
    if (provider == nullptr || env == nullptr)
    {
        return errc::unavailable;
    }
    for (uint32_t round = 0; round < k_max_wait_rounds; ++round)
    {
        const result<nanoseconds> on_clock = provider->now(id);
        if (!on_clock)
        {
            return on_clock.error();
        }
        if (on_clock.value() >= deadline)
        {
            return errc::ok;
        }
        nanoseconds mono_deadline = deadline;
        if (id != clock_id::monotonic)
        {
            const result<nanoseconds> mono = provider->now(clock_id::monotonic);
            if (!mono)
            {
                return mono.error();
            }
            mono_deadline = core::saturating_add(mono.value(), deadline - on_clock.value());
        }
        const errc e = env->wait_until(monotonic_time{mono_deadline});
        if (e != errc::ok)
        {
            return e;
        }
    }
    return errc::cancelled;
}

} // namespace

// ── native C++ API ──────────────────────────────────────────────

result<clock_id> from_posix_clock(clockid_t clock) noexcept
{
    if (clock == CHRONOS_CLOCK_REALTIME)
    {
        return clock_id::realtime;
    }
    if (clock == CHRONOS_CLOCK_MONOTONIC)
    {
        return clock_id::monotonic;
    }
#ifdef CHRONOS_CLOCK_MONOTONIC_RAW
    if (clock == CHRONOS_CLOCK_MONOTONIC_RAW)
    {
        return clock_id::raw_monotonic;
    }
#endif
#ifdef CHRONOS_CLOCK_BOOTTIME
    if (clock == CHRONOS_CLOCK_BOOTTIME)
    {
        return clock_id::boottime;
    }
#endif
    if (clock == CHRONOS_CLOCK_TAI)
    {
        return clock_id::tai;
    }
    return errc::invalid_argument;
}

result<nanoseconds> now(clock_id id) noexcept
{
    const clock_provider* provider = registered_clock_provider();
    if (provider == nullptr)
    {
        return errc::unavailable;
    }
    return provider->now(id);
}

errc sleep_for(nanoseconds duration, nanoseconds* remaining) noexcept
{
    if (duration < nanoseconds::zero())
    {
        return errc::invalid_argument;
    }
    if (registered_wait_environment() == nullptr)
    {
        return errc::unavailable;
    }
    const result<nanoseconds> start = now(clock_id::monotonic);
    if (!start)
    {
        return start.error();
    }
    const nanoseconds deadline = core::saturating_add(start.value(), duration);
    const errc e = wait_on(clock_id::monotonic, deadline);
    if (e == errc::cancelled && remaining != nullptr)
    {
        const result<nanoseconds> t = now(clock_id::monotonic);
        const nanoseconds left = t ? deadline - t.value() : duration;
        *remaining = (left > nanoseconds::zero()) ? left : nanoseconds::zero();
    }
    return e;
}

errc sleep_until(clock_id id, nanoseconds deadline) noexcept
{
    return wait_on(id, deadline);
}

int to_errno(errc e) noexcept
{
    switch (e)
    {
        case errc::ok: return 0;
        case errc::unavailable: return ENOSYS;
        case errc::unsynchronised:
        case errc::retry:
        case errc::busy:
        case errc::would_block:
        case errc::no_resources: return EAGAIN;
        case errc::rejected: return EPERM;
        case errc::cancelled: return EINTR;
        default: return EINVAL;
    }
}

} // namespace chronos::compat

// ── C ABI ───────────────────────────────────────────────────────

using chronos::clock_id;
using chronos::errc;
using chronos::nanoseconds;
using chronos::result;
namespace compat = chronos::compat;

extern "C" int chronos_clock_gettime(clockid_t clock, struct timespec* ts)
{
    const result<clock_id> id = compat::from_posix_clock(clock);
    if (!id || ts == nullptr)
    {
        return EINVAL;
    }
    const result<nanoseconds> t = compat::now(id.value());
    if (!t)
    {
        return compat::to_errno(t.error());
    }
    compat::to_timespec(t.value(), *ts);
    return 0;
}

extern "C" int chronos_clock_getres(clockid_t clock, struct timespec* res)
{
    const result<clock_id> id = compat::from_posix_clock(clock);
    if (!id)
    {
        return EINVAL;
    }
    const compat::clock_provider* provider = compat::registered_clock_provider();
    if (provider == nullptr)
    {
        return ENOSYS;
    }
    const result<nanoseconds> r = provider->resolution(id.value());
    if (!r)
    {
        return compat::to_errno(r.error());
    }
    if (res != nullptr)
    {
        compat::to_timespec(r.value(), *res);
    }
    return 0;
}

extern "C" int chronos_gettimeofday(struct timeval* tv)
{
    if (tv == nullptr)
    {
        return EINVAL;
    }
    const result<nanoseconds> t = compat::now(clock_id::realtime);
    if (!t)
    {
        return compat::to_errno(t.error());
    }
    const int64_t us = chronos::core::detail::floor_div(t.value().count(), compat::k_ns_per_us);
    const int64_t s = chronos::core::detail::floor_div(us, 1'000'000);
    tv->tv_sec = static_cast<time_t>(s);
    tv->tv_usec = static_cast<suseconds_t>(chronos::core::detail::floor_mod(us, 1'000'000));
    return 0;
}

extern "C" int chronos_time(time_t* out)
{
    if (out == nullptr)
    {
        return EINVAL;
    }
    const result<nanoseconds> t = compat::now(clock_id::realtime);
    if (!t)
    {
        return compat::to_errno(t.error());
    }
    *out = static_cast<time_t>(
        chronos::core::detail::floor_div(t.value().count(), compat::k_ns_per_s));
    return 0;
}

extern "C" int chronos_clock_settime(clockid_t clock, const struct timespec* ts)
{
    const result<clock_id> id = compat::from_posix_clock(clock);
    if (!id || ts == nullptr || compat::is_monotonic_domain(id.value()))
    {
        return EINVAL;
    }
    const result<nanoseconds> t = compat::from_timespec(*ts);
    if (!t || t.value() < nanoseconds::zero())
    {
        return EINVAL;
    }
    compat::clock_writer* writer = compat::registered_clock_writer();
    if (writer == nullptr)
    {
        return EPERM;
    }
    return compat::to_errno(writer->set(id.value(), t.value()));
}

extern "C" int chronos_nanosleep(const struct timespec* req, struct timespec* rem)
{
    if (req == nullptr)
    {
        return EINVAL;
    }
    const result<nanoseconds> d = compat::from_timespec(*req);
    if (!d || d.value() < nanoseconds::zero())
    {
        return EINVAL;
    }
    nanoseconds left{0};
    const errc e = compat::sleep_for(d.value(), &left);
    if (e == errc::cancelled && rem != nullptr)
    {
        compat::to_timespec(left, *rem);
    }
    return compat::to_errno(e);
}

extern "C" int chronos_clock_nanosleep(clockid_t clock, int flags, const struct timespec* req,
                                       struct timespec* rem)
{
    const result<clock_id> id = compat::from_posix_clock(clock);
    if (!id || req == nullptr)
    {
        return EINVAL;
    }
    const result<nanoseconds> t = compat::from_timespec(*req);
    if (!t)
    {
        return EINVAL;
    }
    if ((static_cast<unsigned>(flags) & static_cast<unsigned>(CHRONOS_TIMER_ABSTIME)) != 0U)
    {
        return compat::to_errno(compat::sleep_until(id.value(), t.value()));
    }
    if (t.value() < nanoseconds::zero())
    {
        return EINVAL;
    }
    nanoseconds left{0};
    const errc e = compat::sleep_for(t.value(), &left);
    if (e == errc::cancelled && rem != nullptr)
    {
        compat::to_timespec(left, *rem);
    }
    return compat::to_errno(e);
}
