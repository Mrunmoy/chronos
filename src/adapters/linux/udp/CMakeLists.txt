# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(adapter_linux_udp
    SOURCES udp_transport.cpp
    PUBLIC_DEPS chronos::adapter_linux chronos::sync)
