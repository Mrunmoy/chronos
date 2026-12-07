# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

option(CHRONOS_DISCIPLINE_FLOAT "Build the optional floating-point servo variant" OFF)

set(_discipline_sources
    clock_control.cpp
    discipline.cpp
    intersection.cpp
    outlier_filter.cpp
    servo.cpp
    slewer.cpp
    temperature.cpp)
if(CHRONOS_DISCIPLINE_FLOAT)
    list(APPEND _discipline_sources servo_float.cpp)
endif()

chronos_add_module(discipline
    SOURCES ${_discipline_sources}
    PUBLIC_DEPS chronos::core chronos::sync chronos::timekeeping)
if(CHRONOS_DISCIPLINE_FLOAT)
    target_compile_definitions(chronos_discipline PUBLIC CHRONOS_DISCIPLINE_FLOAT=1)
endif()
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
