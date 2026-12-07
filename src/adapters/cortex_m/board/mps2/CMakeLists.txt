# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# MPS2 (QEMU mps2-an385/an386/an500) firmware kit, the one board kit of every MPS2 firmware in
# the tree (adapter validation, std::chrono/POSIX examples). Built only in bare-metal Arm
# builds. Usage in a firmware project:
#
#   add_executable(fw main.cpp)
#   target_link_libraries(fw PRIVATE chronos::board_mps2 ...)
#   chronos_mps2_firmware(fw)
#
# chronos::board_mps2         startup.c + mps2.ld + newlib-nano without start files, and the
#                             default hooks (UART init, semihosting exit) unless the firmware
#                             defines chronos_board_init/exit/fault itself;
# chronos::board_mps2_console UART console and register helpers only (other C runtimes).

add_library(chronos_board_mps2_console STATIC console.cpp)
add_library(chronos::board_mps2_console ALIAS chronos_board_mps2_console)
target_include_directories(chronos_board_mps2_console PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(chronos_board_mps2_console PUBLIC cxx_std_20)
target_compile_options(chronos_board_mps2_console PRIVATE -Wall -Wextra -Werror -Wpedantic
    -Wconversion -Wold-style-cast -fno-exceptions -fno-rtti)

add_library(chronos_board_mps2 STATIC startup.c semihosting.cpp)
add_library(chronos::board_mps2 ALIAS chronos_board_mps2)
target_link_libraries(chronos_board_mps2 PUBLIC chronos_board_mps2_console)
# startup.c needs the stack-top object address in a function-pointer table (not ISO C).
target_compile_options(chronos_board_mps2 PRIVATE -Wall -Wextra -Werror
    $<$<COMPILE_LANGUAGE:CXX>:-Wpedantic -Wconversion -Wold-style-cast -fno-exceptions -fno-rtti>)
# The vector table must survive --gc-sections and archive member selection; startup.c replaces
# the C library's start files.
target_link_options(chronos_board_mps2 INTERFACE "-Wl,--undefined=g_vectors" -nostartfiles
    --specs=nano.specs)

set(CHRONOS_MPS2_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/mps2.ld" CACHE INTERNAL "")

# chronos_mps2_firmware(<target>): linker script, .elf suffix and <target>.map (with --cref).
function(chronos_mps2_firmware target)
    target_link_options(${target} PRIVATE "-T${CHRONOS_MPS2_LINKER_SCRIPT}"
        "LINKER:-Map=$<TARGET_FILE_DIR:${target}>/${target}.map" "LINKER:--cref")
    set_target_properties(${target} PROPERTIES SUFFIX ".elf" LINK_DEPENDS "${CHRONOS_MPS2_LINKER_SCRIPT}")
endfunction()
