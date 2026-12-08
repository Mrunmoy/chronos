// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include <chronos/calendar/civil.hpp>
#include <chronos/calendar/default_leap_table.hpp>

#include <cstdio>

int main()
{
    const chronos::calendar::civil_date d{2026, 12, 9};
    const auto day = chronos::calendar::to_days(d);
    if (!day)
    {
        std::printf("calendar_leap: FAIL to_days\n");
        return 1;
    }
    const auto back = chronos::calendar::from_days(day.value());
    if (!back)
    {
        std::printf("calendar_leap: FAIL from_days\n");
        return 1;
    }
    const auto leaps = chronos::calendar::default_leap_table();
    const bool ok = back.value().year == 2026 && back.value().month == 12 &&
                    back.value().day == 9 && !leaps.entries().empty();
    std::printf("calendar_leap: day_number=%lld leaps=%zu\n",
                static_cast<long long>(day.value()), leaps.entries().size());
    std::printf("calendar_leap: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
