# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# portable_clock.cpp is compiled unchanged for both deployments:
# * hosted builds: an ordinary executable on the platform C library (Chronos not linked);
# * arm-none-eabi builds for an emulated MPS2 board: firmware on chronos::compat_newlib.

if(NOT CMAKE_CROSSCOMPILING)
    add_executable(portable_clock portable_clock.cpp)
    target_compile_features(portable_clock PRIVATE cxx_std_20)
    chronos_apply_warnings(portable_clock)
    add_test(NAME portable_clock_host COMMAND portable_clock)
    set_tests_properties(portable_clock_host PROPERTIES LABELS "example"
                         PASS_REGULAR_EXPRESSION "portable_clock: PASS")
    return()
endif()

if(NOT (CMAKE_SYSTEM_NAME STREQUAL "Generic" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
   OR NOT TARGET chronos::compat_newlib OR NOT TARGET chronos::board_mps2
   OR NOT CHRONOS_ARM_CPU MATCHES "^cortex-m(4|7)$")
    return()
endif()

if(NOT TARGET chronos_example_mps2_board)
    add_subdirectory(../qemu_std_chrono/board "${CMAKE_BINARY_DIR}/examples/mps2_board")
endif()

# newlib-nano stdio allocates the stdout buffer, so this firmware has a small static heap.
chronos_mps2_std_firmware(portable_clock_mps2 SOURCES portable_clock.cpp SBRK arena)
chronos_apply_warnings(portable_clock_mps2)

enable_testing()
find_package(Python3 COMPONENTS Interpreter QUIET)
find_program(CHRONOS_QEMU_SYSTEM_ARM qemu-system-arm)
if(Python3_Interpreter_FOUND AND CHRONOS_QEMU_SYSTEM_ARM)
    if(CHRONOS_ARM_CPU STREQUAL "cortex-m4")
        set(_machine mps2-an386)
    else()
        set(_machine mps2-an500)
    endif()
    add_test(NAME portable_clock_qemu
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/../qemu_std_chrono/run_qemu.py"
                --qemu "${CHRONOS_QEMU_SYSTEM_ARM}" --machine ${_machine}
                --elf "$<TARGET_FILE:portable_clock_mps2>"
                --done "^board: main returned -?[0-9]+$" --no-checks
                --expect-line "^portable_clock: PASS$"
                --expect-line "^board: main returned 0$")
    set_tests_properties(portable_clock_qemu PROPERTIES LABELS "qemu;example" TIMEOUT 120)
endif()
