// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include <chronos/ptp/bmca.hpp>

#include <array>
#include <cstdio>

int main()
{
    chronos::ptp::dataset a{};
    chronos::ptp::dataset b{};
    a.priority1 = 100;
    b.priority1 = 128;
    a.identity = chronos::ptp::clock_identity::from_mac({1, 2, 3, 4, 5, 6});
    b.identity = chronos::ptp::clock_identity::from_mac({7, 8, 9, 10, 11, 12});
    const auto cmp = chronos::ptp::compare(&a, &b);
    const bool ok = chronos::ptp::prefers_a(cmp);
    std::printf("ptp_bmca: comparison=%d\n", static_cast<int>(cmp));
    std::printf("ptp_bmca: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
