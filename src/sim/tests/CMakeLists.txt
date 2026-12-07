# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

# Reusable transport contract suite (header-only GoogleTest). Adapter workstreams link
# chronos::sim_transport_contract and instantiate the suite with their own harness.
add_library(chronos_sim_transport_contract INTERFACE)
target_include_directories(chronos_sim_transport_contract INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(chronos_sim_transport_contract INTERFACE chronos::sync GTest::gtest)
add_library(chronos::sim_transport_contract ALIAS chronos_sim_transport_contract)

chronos_add_test(chronos_sim_tests
    SOURCES test_engine.cpp test_random.cpp test_oscillator.cpp test_sim_clocksource.cpp
        test_sim_clockevent.cpp test_clocks.cpp test_network.cpp test_sim_transport.cpp
        test_transport_contract.cpp test_scenario.cpp test_determinism.cpp
    DEPS chronos::sim chronos::sim_transport_contract
    LABELS sim)
target_include_directories(chronos_sim_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# Accelerated long-duration runs: a plain CTest entry labelled only "stress" so that
# `ctest -LE stress` gives the short regression set.
if(TARGET chronos::sim_timekeeping)
    add_executable(chronos_sim_stress_tests test_long_run.cpp)
    target_link_libraries(chronos_sim_stress_tests PRIVATE
        chronos::sim_timekeeping GTest::gtest GTest::gtest_main)
    target_compile_features(chronos_sim_stress_tests PRIVATE cxx_std_20)
    chronos_apply_warnings(chronos_sim_stress_tests)
    chronos_apply_sanitizers(chronos_sim_stress_tests)
    add_test(NAME sim_long_run COMMAND chronos_sim_stress_tests)
    set_tests_properties(sim_long_run PROPERTIES LABELS "stress;sim" TIMEOUT 1800)
endif()
