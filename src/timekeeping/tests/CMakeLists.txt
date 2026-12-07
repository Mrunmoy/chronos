# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_timekeeping_tests
    SOURCES test_timekeeper.cpp test_timekeeper_concurrency.cpp
    DEPS chronos::timekeeping chronos::test_support
    LABELS timekeeping)
