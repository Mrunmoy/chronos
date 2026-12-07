# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_ptp_tests
    SOURCES test_message.cpp test_bmca.cpp test_delay.cpp test_port.cpp test_port_network.cpp
    DEPS chronos::ptp
    LABELS ptp)
if(TARGET chronos_ptp_tests)
    target_include_directories(chronos_ptp_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
