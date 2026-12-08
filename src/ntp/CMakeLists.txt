# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(ntp
    SOURCES packet.cpp on_wire.cpp nts.cpp nts_ke.cpp peer.cpp client_core.cpp sntp_client.cpp
            clock_filter.cpp selection.cpp ntp_client.cpp server.cpp
    PUBLIC_DEPS chronos::core chronos::sync)
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
