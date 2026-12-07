# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Reusable MPS2 (QEMU mps2-an385/an386/an500) firmware kit: startup, linker script, UART0
# console, semihosting exit. Built only in bare-metal Arm builds. Usage in a firmware project:
#
#   add_executable(fw main.cpp)
#   target_link_libraries(fw PRIVATE chronos::board_mps2 ...)
#   chronos_mps2_firmware(fw)

add_library(chronos_board_mps2 STATIC startup.c board.cpp)
add_library(chronos::board_mps2 ALIAS chronos_board_mps2)
target_include_directories(chronos_board_mps2 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(chronos_board_mps2 PUBLIC cxx_std_20)
# startup.c needs the stack-top object address in a function-pointer table (not ISO C).
target_compile_options(chronos_board_mps2 PRIVATE -Wall -Wextra -Werror
    $<$<COMPILE_LANGUAGE:CXX>:-Wpedantic -Wconversion -Wold-style-cast -fno-exceptions -fno-rtti>)
# Weak vector-table handlers must survive --gc-sections and archive member selection.
target_link_options(chronos_board_mps2 INTERFACE "-Wl,--undefined=g_vectors")

set(CHRONOS_MPS2_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/mps2.ld" CACHE INTERNAL "")

function(chronos_mps2_firmware target)
    target_link_options(${target} PRIVATE "-T${CHRONOS_MPS2_LINKER_SCRIPT}" "-Wl,-Map=$<TARGET_FILE:${target}>.map")
    set_target_properties(${target} PROPERTIES SUFFIX ".elf" LINK_DEPENDS "${CHRONOS_MPS2_LINKER_SCRIPT}")
endfunction()
