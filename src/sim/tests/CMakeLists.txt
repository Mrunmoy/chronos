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
        test_transport_contract.cpp
    DEPS chronos::sim chronos::sim_transport_contract
    LABELS sim)
target_include_directories(chronos_sim_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
