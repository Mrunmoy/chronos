# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(rtc
    SOURCES persistent_state.cpp boot.cpp writeback.cpp
    PUBLIC_DEPS chronos::core chronos::calendar)
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
