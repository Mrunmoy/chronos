# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Cortex-M adapter (header-only): SysTick and DWT clocksources, compare-timer clockevent,
# PRIMASK/BASEPRI locks, MMIO bindings. Logic is host-tested with simulated registers; the
# QEMU firmware (examples/cortex_m_qemu) runs it on emulated Cortex-M0/M3/M4/M7 cores. board/
# holds the one MPS2 and micro:bit firmware kit used by every QEMU firmware in the tree.

chronos_add_module(adapter_cortex_m INTERFACE
    PUBLIC_DEPS chronos::core chronos::clocksource chronos::clockevent)

# Board kit for bare-metal M-profile firmware builds only.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic" AND CMAKE_CXX_FLAGS MATCHES "-mcpu=cortex-m")
    add_subdirectory(board/mps2)
    add_subdirectory(board/microbit)
endif()

if(CHRONOS_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
    add_subdirectory(tests)
endif()
