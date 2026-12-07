// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Cortex-A9 smoke under qemu-system-arm -M vexpress-a9: exercise chronos::core
// integer time arithmetic and print PASS through Angel semihosting.

#include "chronos/core/detail/civil.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace
{

using chronos::core::detail::floor_div;
using chronos::core::detail::floor_mod;

void semihost_write0(const char* msg) noexcept
{
    register std::uint32_t r0 asm("r0") = 0x04U; // SYS_WRITE0
    register const char* r1 asm("r1") = msg;
    asm volatile("svc 0x00123456" : "+r"(r0), "+r"(r1) : : "memory", "cc");
}

[[nodiscard]] bool check_floor() noexcept
{
    // Spot-check INT64_MIN-safe division used by calendar/compat paths.
    if (floor_div(static_cast<std::int64_t>(-5), static_cast<std::int64_t>(3)) != -2)
    {
        return false;
    }
    if (floor_mod(static_cast<std::int64_t>(-5), static_cast<std::int64_t>(3)) != 1)
    {
        return false;
    }
    const chronos::nanoseconds a{1'000'000'000};
    const chronos::nanoseconds b{250'000'000};
    return (a + b).count() == 1'250'000'000;
}

} // namespace

extern "C" int main()
{
    if (!check_floor())
    {
        semihost_write0("CHRONOS-QEMU FAIL: core arithmetic\n");
        return 1;
    }
    semihost_write0("CHRONOS-QEMU PASS\n");
    return 0;
}
