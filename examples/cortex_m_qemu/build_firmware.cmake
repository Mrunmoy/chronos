# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# cmake -DSRC=<chronos root> -DBIN=<dir> -DCPU=<core> -DTOOLCHAIN=<file> -P build_firmware.cmake
#
# Configures the Chronos tree for one Arm core exactly as the arm-* presets do (examples on,
# host tests off), restricted to the modules the firmware needs, and builds cortex_m_qemu.

execute_process(
    COMMAND ${CMAKE_COMMAND} -S ${SRC} -B ${BIN} -G Ninja -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN}
            -DCHRONOS_ARM_CPU=${CPU} -DCMAKE_BUILD_TYPE=MinSizeRel -DCHRONOS_PROFILE=minimal
            -DCHRONOS_WITH_ADAPTERS=ON -DCHRONOS_BUILD_TESTS=OFF -DCHRONOS_BUILD_EXAMPLES=ON
    RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "firmware configure failed for ${CPU}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} --build ${BIN} --target cortex_m_qemu --parallel 2
                RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "firmware build failed for ${CPU}")
endif()
