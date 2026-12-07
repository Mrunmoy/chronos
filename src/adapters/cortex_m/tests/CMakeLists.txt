# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_adapter_cortex_m_tests
    SOURCES test_cortex_m_logic.cpp
    DEPS chronos::adapter_cortex_m chronos::timekeeping
    LABELS adapters)
