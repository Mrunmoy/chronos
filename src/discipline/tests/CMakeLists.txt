# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

set(_discipline_test_sources
    test_wide_math.cpp
    test_servo.cpp
    test_selection.cpp
    test_discipline.cpp
    test_scenarios.cpp
    test_holdover_qualification.cpp)
if(CHRONOS_DISCIPLINE_FLOAT)
    list(APPEND _discipline_test_sources test_servo_float.cpp)
endif()

chronos_add_test(chronos_discipline_tests
    SOURCES ${_discipline_test_sources}
    DEPS chronos::discipline chronos::test_support
    LABELS discipline)
