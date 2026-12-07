# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_clocksource_tests
    SOURCES test_counter_extender.cpp test_clocksource_info.cpp
    DEPS chronos::clocksource
    LABELS clocksource)
