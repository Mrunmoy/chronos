# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(timers
    SOURCES timer_queue.cpp
    PUBLIC_DEPS chronos::core)

# Tickless glue needs the clockevent device interface; it is a separate header-only target
# (chronos::timers_tickless) so chronos::timers itself stays core-only.
if(TARGET chronos::clockevent)
    add_subdirectory(tickless)
endif()

if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
if(CHRONOS_BUILD_BENCHMARKS AND NOT CMAKE_CROSSCOMPILING)
    add_executable(chronos_bench_timers bench/bench_timer_queue.cpp)
    target_link_libraries(chronos_bench_timers PRIVATE chronos::timers)
endif()
