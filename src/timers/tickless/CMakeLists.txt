# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(timers_tickless INTERFACE PUBLIC_DEPS chronos::timers chronos::clockevent)

if(CHRONOS_BUILD_TESTS AND TARGET chronos::timekeeping)
    chronos_add_test(chronos_timers_tickless_tests
        SOURCES tests/test_tickless.cpp
        DEPS chronos::timers_tickless chronos::timekeeping chronos::test_support
        LABELS timers)
endif()
