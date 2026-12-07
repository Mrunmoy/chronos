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
