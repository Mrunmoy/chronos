# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Deterministic simulation (host-side test infrastructure). Unlike the embedded modules it may
# allocate and use the full standard library: HOSTED gives it no -fno-exceptions/-fno-rtti
# library flags and keeps it out of CHRONOS_MODULE_TARGETS (and so out of the allocation/
# exception symbol audit). HOST_ONLY: it needs __int128 and a full hosted runtime, so it is not
# built for bare metal (hosted cross builds such as AArch64 Linux do build it).
# Floating-point contraction is disabled so results are bit-identical on every architecture.

chronos_add_module(sim HOST_ONLY HOSTED
    SOURCES engine.cpp random.cpp oscillator.cpp sim_clocksource.cpp sim_clockevent.cpp
        clocks.cpp network.cpp sim_transport.cpp trace.cpp scenario.cpp
    PUBLIC_DEPS chronos::core chronos::clocksource chronos::clockevent chronos::sync)
if(TARGET chronos_sim)
    target_compile_options(chronos_sim PRIVATE -ffp-contract=off)

    # Optional glue running a timekeeping::timekeeper on simulated counters. timekeeping is
    # not a dependency of sim (_deps_sim), so this target exists only when that module is
    # built; the simulator itself drives any clocksource/clockevent consumer.
    if(TARGET chronos_timekeeping)
        add_library(chronos_sim_timekeeping INTERFACE)
        target_include_directories(chronos_sim_timekeeping INTERFACE
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/timekeeping/include>
            $<INSTALL_INTERFACE:include>)
        target_link_libraries(chronos_sim_timekeeping INTERFACE chronos::sim chronos::timekeeping)
        set_target_properties(chronos_sim_timekeeping PROPERTIES EXPORT_NAME sim_timekeeping)
        add_library(chronos::sim_timekeeping ALIAS chronos_sim_timekeeping)
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/timekeeping/include/" DESTINATION include)
        install(TARGETS chronos_sim_timekeeping EXPORT chronos-targets)
    endif()

    if(CHRONOS_BUILD_TESTS)
        add_subdirectory(tests)
    endif()
endif()
