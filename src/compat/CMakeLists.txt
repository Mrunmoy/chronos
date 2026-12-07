# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# chronos::compat          native API (chronos_* C ABI + registry); every platform.
# chronos::compat_newlib   standard-mode hooks for newlib / newlib-nano + libstdc++ (Generic only).
# chronos::compat_picolibc standard-mode hooks for picolibc (Generic only).

chronos_add_module(compat
    SOURCES registry.cpp posix_clock.cpp timekeeper_clock.cpp
    PUBLIC_DEPS chronos::core chronos::timekeeping)

# POSIX timer_* is built on the timers module and is only compiled when that module exists.
if(TARGET chronos::timers)
    target_sources(chronos_compat PRIVATE posix_timer.cpp)
    target_link_libraries(chronos_compat PUBLIC chronos::timers)
    target_compile_definitions(chronos_compat PUBLIC CHRONOS_COMPAT_HAS_TIMERS=1)
endif()

# The hook libraries define C-library symbols (_gettimeofday, clock_gettime, ...). They are
# never built for hosted systems, so a normal Linux program keeps its own libc.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    add_subdirectory(standard)
endif()

if(CHRONOS_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    add_subdirectory(tests)
endif()
