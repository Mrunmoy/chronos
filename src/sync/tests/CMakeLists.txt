# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_sync_tests
    SOURCES test_contracts.cpp
    DEPS chronos::sync
    LABELS sync)
