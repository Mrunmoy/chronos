# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Cortex-A9 MPCore adapter (header-only): global timer, private timer, GIC helpers.
# Host logic tests use injected registers; QEMU vexpress-a9 firmware exercises MMIO.

chronos_add_module(adapter_cortex_a9 INTERFACE
    PUBLIC_DEPS chronos::core chronos::clocksource chronos::clockevent)

if(CHRONOS_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    chronos_add_test(chronos_adapter_cortex_a9_tests
        SOURCES tests/test_cortex_a9_logic.cpp
        DEPS chronos::adapter_cortex_a9 chronos::timekeeping
        LABELS adapters)
endif()
