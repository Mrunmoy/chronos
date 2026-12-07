# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Cortex-M adapter validation firmware under qemu-system-arm (label "qemu;adapters").
#
# * Bare-metal Arm build with examples (e.g. preset arm-qemu-mps2): builds cortex_m_qemu.elf for
#   the configured core and registers its QEMU run: cortex-m3 -> mps2-an385, cortex-m4 ->
#   mps2-an386, cortex-m7 -> mps2-an500 (board kit chronos::board_mps2), cortex-m0/m0plus ->
#   microbit (chronos::board_microbit; QEMU's micro:bit is a Cortex-M0, which runs Armv6-M code
#   built for the M0+).
# * Host build with tests: for the cores no preset runs, configures the whole tree in a nested
#   build with cmake/toolchains/arm-none-eabi.cmake (the same flow as the presets) and runs the
#   result, for mps2-an385 (M3), mps2-an500 (M7) and microbit (M0).
#
# -icount gives a deterministic virtual clock. Without it QEMU's SysTick (a ptimer driven by host
# time) loses the interval between a wrap and the late servicing of its expiry, so the emulated
# counter itself drifts from the CMSDK reference by tens of microseconds per wrap; with it the
# firmware's comparison is exact.

find_program(CHRONOS_QEMU_SYSTEM_ARM qemu-system-arm)

# chronos_add_cortex_m_qemu_run(<name> <machine> <elf> [FIXTURE <fixture>])
function(chronos_add_cortex_m_qemu_run name machine elf)
    cmake_parse_arguments(ARG "" "FIXTURE" "" ${ARGN})
    add_test(NAME ${name}
        COMMAND ${CHRONOS_QEMU_SYSTEM_ARM} -M ${machine} -nographic -monitor none -icount shift=3
                -semihosting-config enable=on,target=native -kernel ${elf})
    set_tests_properties(${name} PROPERTIES LABELS "qemu;adapters" TIMEOUT 120
        PASS_REGULAR_EXPRESSION "CHRONOS-QEMU PASS" FAIL_REGULAR_EXPRESSION "FAIL")
    if(ARG_FIXTURE)
        set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED ${ARG_FIXTURE})
    endif()
endfunction()

# ── cross build: firmware for the configured core ───────────────

if(CMAKE_SYSTEM_NAME STREQUAL "Generic" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    if(NOT TARGET chronos::adapter_cortex_m OR NOT TARGET chronos::timekeeping)
        return()
    endif()
    if(CHRONOS_ARM_CPU MATCHES "^cortex-m0" AND TARGET chronos::board_microbit)
        set(_machine microbit)
        add_executable(cortex_m_qemu main_microbit.cpp)
        target_link_libraries(cortex_m_qemu PRIVATE chronos::timekeeping chronos::adapter_cortex_m
                              chronos::board_microbit)
        chronos_microbit_firmware(cortex_m_qemu)
    elseif(CHRONOS_ARM_CPU MATCHES "^cortex-m(3|4|7)$" AND TARGET chronos::board_mps2)
        if(CHRONOS_ARM_CPU STREQUAL "cortex-m3")
            set(_machine mps2-an385)
        elseif(CHRONOS_ARM_CPU STREQUAL "cortex-m4")
            set(_machine mps2-an386)
        else()
            set(_machine mps2-an500)
        endif()
        add_executable(cortex_m_qemu main.cpp)
        target_link_libraries(cortex_m_qemu PRIVATE chronos::timekeeping chronos::adapter_cortex_m
                              chronos::board_mps2)
        chronos_mps2_firmware(cortex_m_qemu)
    else()
        message(STATUS "cortex_m_qemu: no emulated board for ${CHRONOS_ARM_CPU}; skipped")
        return()
    endif()
    target_compile_options(cortex_m_qemu PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
    # The kit's default hooks exit through semihosting; libnosys supplies the remaining stubs.
    target_link_options(cortex_m_qemu PRIVATE --specs=nosys.specs)
    if(CHRONOS_QEMU_SYSTEM_ARM)
        enable_testing()
        chronos_add_cortex_m_qemu_run(qemu_cortex_m_run_${_machine} ${_machine}
                                      "$<TARGET_FILE:cortex_m_qemu>")
    endif()
    return()
endif()

# ── host build: nested cross builds for the cores without a preset ─

if(NOT CHRONOS_BUILD_TESTS OR CMAKE_CROSSCOMPILING)
    return()
endif()
find_program(CHRONOS_ARM_GXX arm-none-eabi-g++)
if(NOT CHRONOS_ARM_GXX OR NOT CHRONOS_QEMU_SYSTEM_ARM)
    message(STATUS "cortex_m_qemu: arm-none-eabi-g++ or qemu-system-arm not found; qemu tests disabled")
    return()
endif()

foreach(_pair "mps2-an385;cortex-m3" "mps2-an500;cortex-m7" "microbit;cortex-m0")
    list(GET _pair 0 _machine)
    list(GET _pair 1 _cpu)
    set(_bin "${CMAKE_CURRENT_BINARY_DIR}/tree-${_machine}")
    add_test(NAME qemu_cortex_m_build_${_machine}
        COMMAND ${CMAKE_COMMAND} -DSRC=${PROJECT_SOURCE_DIR} -DBIN=${_bin} -DCPU=${_cpu}
                -DTOOLCHAIN=${PROJECT_SOURCE_DIR}/cmake/toolchains/arm-none-eabi.cmake
                -P ${CMAKE_CURRENT_SOURCE_DIR}/build_firmware.cmake)
    set_tests_properties(qemu_cortex_m_build_${_machine} PROPERTIES
        FIXTURES_SETUP qemu_fw_${_machine} LABELS "qemu;adapters" TIMEOUT 900)
    chronos_add_cortex_m_qemu_run(qemu_cortex_m_run_${_machine} ${_machine}
        "${_bin}/examples/cortex_m_qemu/cortex_m_qemu.elf" FIXTURE qemu_fw_${_machine})
endforeach()
