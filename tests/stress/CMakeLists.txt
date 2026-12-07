# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Accelerated deterministic stress runs on the simulator. Labelled "stress" only (not "unit"):
# the default test presets exclude them; run them with `ctest --preset stress`.
# CHRONOS_STRESS_SCALE lengthens every run, CHRONOS_STRESS_SEED replaces the default seeds.

if(NOT TARGET chronos::sim_timekeeping)
    return()
endif()

function(chronos_add_stress name source)
    cmake_parse_arguments(ARG "" "TIMEOUT" "DEPS" ${ARGN})
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE chronos::sim_timekeeping ${ARG_DEPS}
        GTest::gtest GTest::gtest_main)
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_compile_options(${name} PRIVATE -ffp-contract=off)
    chronos_apply_warnings(${name})
    chronos_apply_sanitizers(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES LABELS "stress" TIMEOUT ${ARG_TIMEOUT})
endfunction()

if(TARGET chronos::discipline)
    chronos_add_stress(stress_discipline stress_discipline.cpp
        DEPS chronos::discipline TIMEOUT 1800)
endif()

if(TARGET chronos::timers_tickless)
    chronos_add_stress(stress_timers stress_timers.cpp
        DEPS chronos::timers_tickless chronos::sim TIMEOUT 3600)
endif()

if(TARGET chronos::calendar AND TARGET chronos::timers_tickless)
    chronos_add_stress(stress_leap_seconds stress_leap_seconds.cpp
        DEPS chronos::calendar chronos::timers_tickless TIMEOUT 1800)
endif()
