// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// std::chrono::steady_clock::now() on the arm-none-eabi libstdc++ (GCC 13.2 Arm GNU
// toolchain) is built without _GLIBCXX_USE_CLOCK_MONOTONIC: chrono.o implements it with
// gettimeofday(), exactly like system_clock::now(), so it would step with realtime. No C
// library hook can tell the two callers apart.
//
// The link therefore uses GNU ld's --wrap for the one symbol
// _ZNSt6chrono3_V212steady_clock3nowEv (set by the chronos::compat_newlib target): every
// undefined reference to it, in application objects and in libstdc++.a members alike, binds to
// __wrap__ZNSt6chrono3_V212steady_clock3nowEv, defined here from Chronos CLOCK_MONOTONIC.
// Nothing is declared in namespace std and no standard header is changed; the libstdc++
// definition stays in the archive (as __real_...) and is simply not referenced.
//
// ABI: the Itanium/AAPCS signature is "time_point now()" with time_point an 8-byte trivially
// copyable class, returned through a caller-provided buffer (r0) under AAPCS; an extern "C"
// function returning the same class type uses the identical convention.

#include "chronos/compat/clock_api.hpp"

#include <chrono>
#include <ratio>
#include <type_traits>

static_assert(std::is_same_v<std::chrono::steady_clock::duration, std::chrono::nanoseconds>,
              "libstdc++ steady_clock is expected to count int64 nanoseconds");
static_assert(std::is_trivially_copyable_v<std::chrono::steady_clock::time_point>);

extern "C" std::chrono::steady_clock::time_point chronos_libstdcxx_steady_now() noexcept
    __asm__("__wrap__ZNSt6chrono3_V212steady_clock3nowEv");

// Without a registered provider steady_clock stays at its epoch (constant, so still
// non-decreasing); it never falls back to realtime.
extern "C" std::chrono::steady_clock::time_point chronos_libstdcxx_steady_now() noexcept
{
    const chronos::result<chronos::nanoseconds> t =
        chronos::compat::now(chronos::clock_id::monotonic);
    return std::chrono::steady_clock::time_point{t.value_or(chronos::nanoseconds{0})};
}
