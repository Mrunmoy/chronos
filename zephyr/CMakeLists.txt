# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Chronos as a Zephyr module (EXTRA_ZEPHYR_MODULES=/path/to/chronos). Builds the header-only
# core/clocksource/clockevent interfaces, timekeeper.cpp, and the Zephyr adapter.

if(NOT CONFIG_CHRONOS)
    return()
endif()

set(CHRONOS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

zephyr_interface_library_named(chronos_headers)
target_include_directories(chronos_headers INTERFACE
    "${CHRONOS_ROOT}/src/core/include"
    "${CHRONOS_ROOT}/src/clocksource/include"
    "${CHRONOS_ROOT}/src/clockevent/include"
    "${CHRONOS_ROOT}/src/timekeeping/include"
    "${CHRONOS_ROOT}/src/adapters/zephyr/include")
zephyr_library_named(chronos)
zephyr_library_sources(
    "${CHRONOS_ROOT}/src/timekeeping/timekeeper.cpp"
    "${CHRONOS_ROOT}/src/adapters/zephyr/zephyr_lock.cpp"
    "${CHRONOS_ROOT}/src/adapters/zephyr/cycle_clocksource.cpp"
    "${CHRONOS_ROOT}/src/adapters/zephyr/k_timer_clockevent.cpp")
zephyr_library_link_libraries(chronos_headers)
# Chronos kernel/HAL style: no exceptions/RTTI in library code.
zephyr_library_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:-std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra>)
zephyr_include_directories(
    "${CHRONOS_ROOT}/src/core/include"
    "${CHRONOS_ROOT}/src/clocksource/include"
    "${CHRONOS_ROOT}/src/clockevent/include"
    "${CHRONOS_ROOT}/src/timekeeping/include"
    "${CHRONOS_ROOT}/src/adapters/zephyr/include")
