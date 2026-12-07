# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_sim_tests
    SOURCES test_engine.cpp test_random.cpp test_oscillator.cpp test_sim_clocksource.cpp
        test_sim_clockevent.cpp test_clocks.cpp
    DEPS chronos::sim
    LABELS sim)
target_include_directories(chronos_sim_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
