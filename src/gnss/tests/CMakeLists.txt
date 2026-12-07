# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_gnss_tests
    SOURCES test_gps_time.cpp test_nmea.cpp
    DEPS chronos::gnss
    LABELS gnss)
