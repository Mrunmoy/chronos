# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(timekeeping
    SOURCES timekeeper.cpp
    PUBLIC_DEPS chronos::core chronos::clocksource)
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
