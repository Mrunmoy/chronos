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

# Wall-clock continuous endurance (one process/state). Not labelled "stress" for default ctest;
# short smoke via CHRONOS_ENDURANCE_SECONDS. Full campaigns use tools/ci/run_continuous_endurance.sh.
# Host-only: the CMAKE -E env wrapper is not run under CMAKE_CROSSCOMPILING_EMULATOR.
if(NOT CMAKE_CROSSCOMPILING
   AND TARGET chronos::discipline AND TARGET chronos::timers AND TARGET chronos::test_support)
    add_executable(continuous_endurance continuous_endurance.cpp)
    target_link_libraries(continuous_endurance PRIVATE
        chronos::discipline chronos::timers chronos::timekeeping chronos::test_support)
    target_compile_features(continuous_endurance PRIVATE cxx_std_20)
    chronos_apply_warnings(continuous_endurance)
    chronos_apply_sanitizers(continuous_endurance)
    add_test(NAME continuous_endurance_smoke
             COMMAND ${CMAKE_COMMAND} -E env CHRONOS_ENDURANCE_SECONDS=3
                     $<TARGET_FILE:continuous_endurance>)
    set_tests_properties(continuous_endurance_smoke PROPERTIES
        LABELS "endurance;smoke" TIMEOUT 60)
endif()

# Accelerated holdover qualification (simulated time). Not an 8 h wall campaign.
# GTest holdover_qualification.* remains in chronos_discipline_tests (cross-friendly).
if(NOT CMAKE_CROSSCOMPILING
   AND TARGET chronos::discipline AND TARGET chronos::test_support)
    add_executable(holdover_qualification holdover_qualification.cpp)
    target_link_libraries(holdover_qualification PRIVATE
        chronos::discipline chronos::timekeeping chronos::test_support)
    target_compile_features(holdover_qualification PRIVATE cxx_std_20)
    chronos_apply_warnings(holdover_qualification)
    chronos_apply_sanitizers(holdover_qualification)
    add_test(NAME holdover_qualification COMMAND holdover_qualification)
    set_tests_properties(holdover_qualification PROPERTIES
        LABELS "unit;qual;holdover;discipline" TIMEOUT 120
        PASS_REGULAR_EXPRESSION "holdover_qual: PASS")
endif()
