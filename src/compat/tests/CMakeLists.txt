# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_compat_tests
    SOURCES test_registry.cpp test_posix_clock.cpp test_sleep.cpp test_compat_concurrency.cpp
    DEPS chronos::compat chronos::test_support
    LABELS compat)
if(TARGET chronos::timers AND TARGET chronos_compat_tests)
    target_sources(chronos_compat_tests PRIVATE test_posix_timer.cpp)
endif()
