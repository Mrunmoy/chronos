# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# cmake -DSRC=<dir> -DBIN=<dir> -DCPU=<core> -DTOOLCHAIN=<file> -P build_firmware.cmake

execute_process(
    COMMAND ${CMAKE_COMMAND} -S ${SRC} -B ${BIN} -G Ninja -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN}
            -DCHRONOS_ARMV_M_CPU=${CPU} -DCMAKE_BUILD_TYPE=MinSizeRel
    RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "firmware configure failed for ${CPU}")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} --build ${BIN} RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "firmware build failed for ${CPU}")
endif()
