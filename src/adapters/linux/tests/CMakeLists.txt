# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

# Platform tests use the real kernel clocks, timers and loopback sockets with short, bounded
# timeouts.
chronos_add_test(chronos_adapter_linux_tests
    SOURCES test_posix_clocksource.cpp test_pthread_lock.cpp test_timerfd_clockevent.cpp
    DEPS chronos::adapter_linux chronos::timekeeping
    LABELS "adapters;platform")

if(TARGET chronos::adapter_linux_udp)
    chronos_add_test(chronos_adapter_linux_udp_tests
        SOURCES test_udp_transport.cpp
        DEPS chronos::adapter_linux_udp chronos::timekeeping
        LABELS "adapters;platform")
endif()
