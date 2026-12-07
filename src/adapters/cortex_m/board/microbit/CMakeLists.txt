# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# BBC micro:bit (QEMU -M microbit, Cortex-M0 / Armv6-M) firmware kit; startup shared with mps2.

add_library(chronos_board_microbit STATIC ../mps2/startup.c board.cpp)
add_library(chronos::board_microbit ALIAS chronos_board_microbit)
target_include_directories(chronos_board_microbit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(chronos_board_microbit PUBLIC cxx_std_20)
target_compile_options(chronos_board_microbit PRIVATE -Wall -Wextra -Werror
    $<$<COMPILE_LANGUAGE:CXX>:-Wpedantic -Wconversion -Wold-style-cast -fno-exceptions -fno-rtti>)
target_link_options(chronos_board_microbit INTERFACE "-Wl,--undefined=g_vectors" -nostartfiles
    --specs=nano.specs)

set(CHRONOS_MICROBIT_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/microbit.ld" CACHE INTERNAL "")

function(chronos_microbit_firmware target)
    target_link_options(${target} PRIVATE "-T${CHRONOS_MICROBIT_LINKER_SCRIPT}"
        "LINKER:-Map=$<TARGET_FILE_DIR:${target}>/${target}.map")
    set_target_properties(${target} PROPERTIES SUFFIX ".elf" LINK_DEPENDS "${CHRONOS_MICROBIT_LINKER_SCRIPT}")
endfunction()
