# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_timers_tests
    SOURCES test_timer_queue.cpp test_timer_model.cpp test_timer_concurrency.cpp
    DEPS chronos::timers
    LABELS timers)

# Long randomized and concurrency runs: excluded from the default ctest run.
#   ctest --preset host-debug -C stress -L stress
if(TARGET chronos_timers_tests)
    add_test(NAME chronos_timers_stress
        COMMAND chronos_timers_tests --gtest_filter=timer_model*:timer_concurrency*
        CONFIGURATIONS stress)
    set_tests_properties(chronos_timers_stress PROPERTIES
        LABELS "stress;timers"
        ENVIRONMENT "CHRONOS_TIMERS_STRESS_SCALE=40"
        TIMEOUT 3600)
endif()
