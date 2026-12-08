// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// software_extender across a 16-bit wrap.

#include <chronos/clocksource/counter_extender.hpp>

#include <cstdio>

int main()
{
    chronos::clocksource::software_extender ext(16);
    uint64_t last = 0;
    bool ok = true;
    // Walk past one full 16-bit period in steps << period.
    for (uint32_t raw = 0; raw < 70000; raw += 1000)
    {
        const uint64_t e = ext.extend(raw & 0xFFFFu);
        if (e < last)
        {
            ok = false;
        }
        last = e;
    }
    const bool wrapped = last > 65535;
    ok = ok && wrapped;
    std::printf("counter_extender: extended=%llu wrapped=%d\n",
                static_cast<unsigned long long>(last), static_cast<int>(wrapped));
    std::printf("counter_extender: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
