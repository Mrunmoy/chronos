# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# AArch64 Arm Generic Timer adapter (header-only).

chronos_add_module(adapter_aarch64 INTERFACE
    PUBLIC_DEPS chronos::core chronos::clocksource chronos::clockevent)

if(CHRONOS_BUILD_TESTS)
    chronos_add_test(chronos_adapter_aarch64_tests
        SOURCES tests/test_generic_timer.cpp
        DEPS chronos::adapter_aarch64 chronos::timekeeping
        LABELS adapters)
endif()
