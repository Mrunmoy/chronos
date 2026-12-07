# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Two roles:
# * Top-level (firmware build): bare-metal firmware for QEMU mps2 boards, configured with
#   cmake/toolchains/baremetal-armv-m.cmake.
# * Inside a host build (examples enabled): registers ctest tests (label "qemu") that configure
#   and build the firmware for Cortex-M3/M4/M7 (mps2) and Cortex-M0 (microbit) and run it under
#   qemu-system-arm.
#
# -icount gives a deterministic virtual clock. Without it QEMU's SysTick (a ptimer driven by host
# time) loses the interval between a wrap and the late servicing of its expiry, so the emulated
# counter itself drifts from the CMSDK reference by tens of microseconds per wrap; with it the
# firmware's comparison is exact.

cmake_minimum_required(VERSION 3.22)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(chronos_cortex_m_qemu LANGUAGES C CXX)
    set(CHRONOS_PROFILE minimal CACHE STRING "")
    set(CHRONOS_WITH_ADAPTERS ON CACHE BOOL "")
    set(CHRONOS_BUILD_TESTS OFF CACHE BOOL "")
    set(CHRONOS_BUILD_EXAMPLES OFF CACHE BOOL "")
    add_subdirectory(../.. chronos)
    if(CHRONOS_ARMV_M_CPU MATCHES "^cortex-m0")
        add_executable(cortex_m_qemu main_microbit.cpp)
        target_link_libraries(cortex_m_qemu PRIVATE chronos::timekeeping chronos::adapter_cortex_m chronos::board_microbit)
        chronos_microbit_firmware(cortex_m_qemu)
    else()
        add_executable(cortex_m_qemu main.cpp)
        target_link_libraries(cortex_m_qemu PRIVATE chronos::timekeeping chronos::adapter_cortex_m chronos::board_mps2)
        chronos_mps2_firmware(cortex_m_qemu)
    endif()
    target_compile_options(cortex_m_qemu PRIVATE -Wall -Wextra -Werror)
    return()
endif()

if(NOT CHRONOS_BUILD_TESTS OR CMAKE_CROSSCOMPILING)
    return()
endif()
find_program(CHRONOS_ARM_GXX arm-none-eabi-g++)
find_program(CHRONOS_QEMU_SYSTEM_ARM qemu-system-arm)
if(NOT CHRONOS_ARM_GXX OR NOT CHRONOS_QEMU_SYSTEM_ARM)
    message(STATUS "cortex_m_qemu: arm-none-eabi-g++ or qemu-system-arm not found; qemu tests disabled")
    return()
endif()

foreach(_pair "mps2-an385;cortex-m3" "mps2-an386;cortex-m4" "mps2-an500;cortex-m7" "microbit;cortex-m0")
    list(GET _pair 0 _machine)
    list(GET _pair 1 _cpu)
    set(_bin "${CMAKE_CURRENT_BINARY_DIR}/${_machine}")
    add_test(NAME qemu_cortex_m_build_${_machine}
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -DBIN=${_bin} -DCPU=${_cpu}
                -DTOOLCHAIN=${PROJECT_SOURCE_DIR}/cmake/toolchains/baremetal-armv-m.cmake
                -P ${CMAKE_CURRENT_SOURCE_DIR}/build_firmware.cmake)
    set_tests_properties(qemu_cortex_m_build_${_machine} PROPERTIES
        FIXTURES_SETUP qemu_fw_${_machine} LABELS "qemu;adapters" TIMEOUT 600)
    add_test(NAME qemu_cortex_m_run_${_machine}
        COMMAND ${CHRONOS_QEMU_SYSTEM_ARM} -M ${_machine} -nographic -monitor none -icount shift=3
                -semihosting-config enable=on,target=native -kernel ${_bin}/cortex_m_qemu.elf)
    set_tests_properties(qemu_cortex_m_run_${_machine} PROPERTIES
        FIXTURES_REQUIRED qemu_fw_${_machine} LABELS "qemu;adapters" TIMEOUT 120
        PASS_REGULAR_EXPRESSION "CHRONOS-QEMU PASS" FAIL_REGULAR_EXPRESSION "FAIL")
endforeach()
