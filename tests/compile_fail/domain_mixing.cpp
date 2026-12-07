// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Each CHRONOS_CASE_* must fail to compile; CHRONOS_CASE_CONTROL must compile, which proves the
// failures come from domain rules and not from a broken include path.

#include "chronos/core/time.hpp"

namespace
{

[[maybe_unused]] void exercise()
{
    const chronos::monotonic_time mono{chronos::nanoseconds{1}};
    const chronos::realtime_time real{chronos::nanoseconds{2}};
    const chronos::raw_monotonic_time raw{chronos::nanoseconds{3}};
    static_cast<void>(mono);
    static_cast<void>(real);
    static_cast<void>(raw);
#if defined(CHRONOS_CASE_CONTROL)
    [[maybe_unused]] const chronos::nanoseconds d = mono - chronos::monotonic_time{};
    [[maybe_unused]] const bool before = mono < chronos::monotonic_time{chronos::nanoseconds{5}};
#elif defined(CHRONOS_CASE_SUBTRACT_ACROSS_DOMAINS)
    [[maybe_unused]] const auto d = real - mono;
#elif defined(CHRONOS_CASE_COMPARE_ACROSS_DOMAINS)
    [[maybe_unused]] const bool b = raw < mono;
#elif defined(CHRONOS_CASE_ASSIGN_ACROSS_DOMAINS)
    chronos::realtime_time r = mono;
    static_cast<void>(r);
#elif defined(CHRONOS_CASE_TICKS_AS_DURATION)
    [[maybe_unused]] const chronos::nanoseconds n = chronos::ticks{5};
#else
#error "select a case"
#endif
}

} // namespace
