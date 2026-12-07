# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Deterministic simulation (host-side test infrastructure). Unlike the embedded modules it may
# allocate and use the full standard library, so it is declared here rather than with
# chronos_add_module(): it gets no -fno-exceptions/-fno-rtti library flags and is not registered
# in CHRONOS_MODULE_TARGETS, which keeps it out of the allocation/exception symbol audit.
# Floating-point contraction is disabled so results are bit-identical on every architecture.

add_library(chronos_sim STATIC
    engine.cpp
    random.cpp
    oscillator.cpp
    sim_clocksource.cpp
    sim_clockevent.cpp
    clocks.cpp
    network.cpp
    sim_transport.cpp)
target_include_directories(chronos_sim PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_compile_features(chronos_sim PUBLIC cxx_std_20)
target_link_libraries(chronos_sim PUBLIC
    chronos::core chronos::clocksource chronos::clockevent chronos::sync)
target_compile_options(chronos_sim PRIVATE -ffp-contract=off)
chronos_apply_warnings(chronos_sim)
chronos_apply_sanitizers(chronos_sim)
set_target_properties(chronos_sim PROPERTIES EXPORT_NAME sim)
add_library(chronos::sim ALIAS chronos_sim)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/" DESTINATION include)
install(TARGETS chronos_sim EXPORT chronos-targets ARCHIVE DESTINATION lib)

if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
