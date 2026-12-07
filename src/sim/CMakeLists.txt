# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Deterministic simulation (host-side test infrastructure). Unlike the embedded modules it may
# allocate and use the full standard library, so it is declared here rather than with
# chronos_add_module(): it gets no -fno-exceptions/-fno-rtti library flags and is not registered
# in CHRONOS_MODULE_TARGETS, which keeps it out of the allocation/exception symbol audit.
# Floating-point contraction is disabled so results are bit-identical on every architecture.

# Host (and hosted cross, e.g. AArch64 Linux) only: needs __int128 and a full hosted runtime.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    return()
endif()

add_library(chronos_sim STATIC
    engine.cpp
    random.cpp
    oscillator.cpp
    sim_clocksource.cpp
    sim_clockevent.cpp
    clocks.cpp
    network.cpp
    sim_transport.cpp
    trace.cpp
    scenario.cpp)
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

# Optional glue running a timekeeping::timekeeper on simulated counters. timekeeping is not a
# declared dependency of sim, so this target exists only when that module is built.
if(TARGET chronos_timekeeping)
    add_library(chronos_sim_timekeeping INTERFACE)
    target_include_directories(chronos_sim_timekeeping INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/timekeeping/include> $<INSTALL_INTERFACE:include>)
    target_link_libraries(chronos_sim_timekeeping INTERFACE chronos::sim chronos::timekeeping)
    set_target_properties(chronos_sim_timekeeping PROPERTIES EXPORT_NAME sim_timekeeping)
    add_library(chronos::sim_timekeeping ALIAS chronos_sim_timekeeping)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/timekeeping/include/" DESTINATION include)
    install(TARGETS chronos_sim_timekeeping EXPORT chronos-targets)
endif()

if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
