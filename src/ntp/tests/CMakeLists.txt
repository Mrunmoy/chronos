# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_ntp_tests
    SOURCES test_timestamp.cpp test_packet.cpp test_on_wire.cpp test_sntp_client.cpp
        test_mitigation.cpp test_ntp_client.cpp test_server.cpp test_nts.cpp
        test_nts_sim_peer.cpp test_nts_ke.cpp
    DEPS chronos::ntp
    LABELS ntp)
target_include_directories(chronos_ntp_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
add_subdirectory(interop)
