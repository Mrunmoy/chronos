# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(ptp
    SOURCES message.cpp bmca.cpp delay.cpp correlator.cpp port.cpp
    PUBLIC_DEPS chronos::core chronos::sync)
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
