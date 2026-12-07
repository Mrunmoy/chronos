# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Mission section 19 acceptance firmware: Cortex-M4F on QEMU's MPS2-AN386 (Cortex-M7 on
# MPS2-AN500). Built only in an arm-none-eabi cross build with chronos::compat_newlib; the
# QEMU run is a CTest test labelled "qemu".

if(NOT (CMAKE_SYSTEM_NAME STREQUAL "Generic" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
   OR NOT TARGET chronos::compat_newlib OR NOT TARGET chronos::board_mps2)
    return()
endif()
if(CHRONOS_ARM_CPU STREQUAL "cortex-m4")
    set(CHRONOS_QEMU_MPS2_MACHINE mps2-an386 CACHE INTERNAL "")
elseif(CHRONOS_ARM_CPU STREQUAL "cortex-m7")
    set(CHRONOS_QEMU_MPS2_MACHINE mps2-an500 CACHE INTERNAL "")
else()
    message(STATUS "qemu_std_chrono: no emulated MPS2 board for ${CHRONOS_ARM_CPU}; skipped")
    return()
endif()

if(NOT TARGET chronos_example_mps2_board)
    add_subdirectory(board)
endif()

chronos_mps2_std_firmware(qemu_std_chrono SOURCES app/main.cpp SBRK forbidden)
chronos_apply_warnings(qemu_std_chrono)
# CLOCK_MONOTONIC_RAW is a GNU extension in <time.h> (newlib: __GNU_VISIBLE).
target_compile_definitions(qemu_std_chrono PRIVATE _GNU_SOURCE)

# The top-level project enables CTest only with host unit tests; cross builds run this
# directory's tests with: ctest --test-dir <build>/examples/qemu_std_chrono -L qemu
enable_testing()
find_package(Python3 COMPONENTS Interpreter QUIET)
find_program(CHRONOS_QEMU_SYSTEM_ARM qemu-system-arm)
find_program(CHRONOS_ARM_SIZE arm-none-eabi-size)
if(Python3_Interpreter_FOUND AND CHRONOS_QEMU_SYSTEM_ARM)
    add_test(NAME qemu_std_chrono
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/run_qemu.py"
                --qemu "${CHRONOS_QEMU_SYSTEM_ARM}" --machine ${CHRONOS_QEMU_MPS2_MACHINE}
                --elf "$<TARGET_FILE:qemu_std_chrono>"
                --map "$<TARGET_FILE_DIR:qemu_std_chrono>/qemu_std_chrono.map"
                --nm "${CMAKE_NM}" --size "${CHRONOS_ARM_SIZE}" --objdump "${CMAKE_OBJDUMP}"
                --expect-result --zero-heap --report "${CMAKE_CURRENT_BINARY_DIR}/qemu_std_chrono.report.txt")
    set_tests_properties(qemu_std_chrono PROPERTIES LABELS "qemu" TIMEOUT 120)
endif()

# ── picolibc variant (C application; picolibc crt0 and picolibc.ld) ─

if(NOT TARGET chronos::compat_picolibc)
    return()
endif()
add_library(chronos_example_mps2_board_picolibc OBJECT board/board.cpp picolibc/picolibc_support.cpp)
target_include_directories(chronos_example_mps2_board_picolibc PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/board/include")
# picolibc's crt0 does the start-up, so only the kit's console/register part is linked.
target_link_libraries(chronos_example_mps2_board_picolibc PUBLIC chronos::compat_picolibc
                      chronos::timekeeping chronos::clockevent chronos::board_mps2_console)
target_compile_options(chronos_example_mps2_board_picolibc PRIVATE -fno-exceptions -fno-rtti)

add_executable(qemu_std_chrono_picolibc picolibc/main.c)
set_target_properties(qemu_std_chrono_picolibc PROPERTIES SUFFIX ".elf" C_STANDARD 11)
target_link_libraries(qemu_std_chrono_picolibc PRIVATE chronos_example_mps2_board_picolibc)
target_compile_options(qemu_std_chrono_picolibc PRIVATE -Wall -Wextra -Werror)
target_link_options(qemu_std_chrono_picolibc PRIVATE
    "LINKER:--defsym=__stack_size=0x2000"
    "LINKER:--defsym=__stack_top__=__stack"
    "LINKER:--defsym=__stack_bottom__=__stack-0x2000"
    "LINKER:-Map=$<TARGET_FILE_DIR:qemu_std_chrono_picolibc>/qemu_std_chrono_picolibc.map"
    "LINKER:--cref")
if(Python3_Interpreter_FOUND AND CHRONOS_QEMU_SYSTEM_ARM)
    add_test(NAME qemu_std_chrono_picolibc
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/run_qemu.py"
                --qemu "${CHRONOS_QEMU_SYSTEM_ARM}" --machine ${CHRONOS_QEMU_MPS2_MACHINE}
                --elf "$<TARGET_FILE:qemu_std_chrono_picolibc>" --libc picolibc
                --map "$<TARGET_FILE_DIR:qemu_std_chrono_picolibc>/qemu_std_chrono_picolibc.map"
                --nm "${CMAKE_NM}" --size "${CHRONOS_ARM_SIZE}" --objdump "${CMAKE_OBJDUMP}"
                --expect-result --zero-heap
                --report "${CMAKE_CURRENT_BINARY_DIR}/qemu_std_chrono_picolibc.report.txt")
    set_tests_properties(qemu_std_chrono_picolibc PROPERTIES LABELS "qemu" TIMEOUT 120)
endif()
