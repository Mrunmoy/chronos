# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Linux host adapter: chronos::adapter_linux (clock_gettime clocksource, timerfd clockevent,
# pthread lock) and, with the sync module, chronos::adapter_linux_udp (UDP datagram transport
# with software timestamps).

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    return()
endif()

chronos_add_module(adapter_linux
    SOURCES posix_clocksource.cpp pthread_lock.cpp timerfd_clockevent.cpp
    PUBLIC_DEPS chronos::core chronos::clocksource chronos::clockevent pthread)

if(TARGET chronos::sync)
    add_subdirectory(udp)
else()
    message(STATUS "adapter_linux: sync module disabled; UDP transport not built")
endif()

if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
