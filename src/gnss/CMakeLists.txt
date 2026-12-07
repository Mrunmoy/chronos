# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(gnss
    SOURCES nmea.cpp nmea_time.cpp pps.cpp pulse_matcher.cpp pps_reference.cpp
    PUBLIC_DEPS chronos::core chronos::sync)
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
