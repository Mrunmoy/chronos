# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_rtc_tests
    SOURCES test_persistent_state.cpp test_boot.cpp test_writeback.cpp
    DEPS chronos::rtc
    LABELS rtc)

# End-to-end boot/sync/write-back with the real timekeeper (and the sync adapter when built).
if(CHRONOS_WITH_TIMEKEEPING)
    set(_deps chronos::rtc chronos::timekeeping chronos::test_support)
    if(CHRONOS_WITH_SYNC)
        list(APPEND _deps chronos::sync)
    endif()
    chronos_add_test(chronos_rtc_integration_tests
        SOURCES test_integration.cpp
        DEPS ${_deps}
        LABELS rtc)
endif()
