# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Cortex-A9 library smoke under qemu-system-arm (Versatile Express).
# Preset: arm-qemu-vexpress-a9 (inherits arm-cortex-a9 with examples on).

if(NOT (CMAKE_SYSTEM_NAME STREQUAL "Generic" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
   OR NOT CHRONOS_ARM_CPU STREQUAL "cortex-a9" OR NOT TARGET chronos::core)
    return()
endif()

find_program(CHRONOS_QEMU_SYSTEM_ARM qemu-system-arm)

add_executable(cortex_a_qemu startup.c main.cpp)
target_link_libraries(cortex_a_qemu PRIVATE
    chronos::core chronos::timekeeping chronos::adapter_cortex_a9)
target_compile_options(cortex_a_qemu PRIVATE -Wall -Wextra -Werror)
target_compile_options(cortex_a_qemu PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
target_link_options(cortex_a_qemu PRIVATE
    -nostartfiles
    -Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/vexpress-a9.ld
    -Wl,--gc-sections
    --specs=nano.specs
    --specs=nosys.specs)

if(CHRONOS_QEMU_SYSTEM_ARM)
    enable_testing()
    add_test(NAME qemu_cortex_a9_run_vexpress
        COMMAND ${CHRONOS_QEMU_SYSTEM_ARM} -M vexpress-a9 -cpu cortex-a9 -nographic -monitor none
                -audio none
                -semihosting-config enable=on,target=native
                -kernel $<TARGET_FILE:cortex_a_qemu>)
    set_tests_properties(qemu_cortex_a9_run_vexpress PROPERTIES
        LABELS "qemu;adapters"
        TIMEOUT 60
        PASS_REGULAR_EXPRESSION "CHRONOS-QEMU PASS"
        # Match firmware FAIL lines only. Host audio backends print "Failed to open"
        # which would false-positive a bare "FAIL" regex on GitHub-hosted runners.
        FAIL_REGULAR_EXPRESSION "CHRONOS-QEMU FAIL|FAIL:")
endif()
