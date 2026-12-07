# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_ptp_tests
    SOURCES test_message.cpp test_bmca.cpp test_delay.cpp test_port.cpp test_port_network.cpp
    DEPS chronos::ptp
    LABELS ptp)
if(TARGET chronos_ptp_tests)
    target_include_directories(chronos_ptp_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# linuxptp interop (real network, needs root, ptp4l and a veth pair); off by default.
option(CHRONOS_INTEROP_TESTS "Build interop tests that talk to external implementations" OFF)
if(CHRONOS_INTEROP_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    chronos_add_test(chronos_ptp_interop_tests
        SOURCES interop/test_linuxptp_interop.cpp
        DEPS chronos::ptp
        LABELS interop NO_UNIT_LABEL
        PROPERTIES RUN_SERIAL TRUE)
    if(TARGET chronos_ptp_interop_tests)
        target_include_directories(chronos_ptp_interop_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/interop")
    endif()
endif()
