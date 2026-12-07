# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Chronos time base and newlib system calls for the standard-library MPS2 examples, on top of
# the MPS2 board kit (chronos::board_mps2: startup, linker script, registers, console). This
# object library defines the kit's board hooks itself (no semihosting in these images) and
# each firmware adds one _sbrk policy source.

if(NOT TARGET chronos::board_mps2)
    message(FATAL_ERROR "qemu_std_chrono/board needs the MPS2 board kit (CHRONOS_WITH_ADAPTERS)")
endif()

add_library(chronos_example_mps2_board OBJECT board.cpp syscalls.cpp)
target_include_directories(chronos_example_mps2_board PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(chronos_example_mps2_board PUBLIC chronos::board_mps2 chronos::compat_newlib
                      chronos::timekeeping chronos::clockevent)
target_compile_options(chronos_example_mps2_board PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)

# chronos_mps2_std_firmware(<target> SOURCES ... SBRK <forbidden|arena>)
function(chronos_mps2_std_firmware target)
    cmake_parse_arguments(ARG "" "SBRK" "SOURCES" ${ARGN})
    add_executable(${target} ${ARG_SOURCES}
        "${CHRONOS_MPS2_STD_BOARD_DIR}/sbrk_${ARG_SBRK}.cpp")
    target_link_libraries(${target} PRIVATE chronos_example_mps2_board)
    target_compile_options(${target} PRIVATE -fno-exceptions -fno-rtti)
    chronos_mps2_firmware(${target})
endfunction()
set(CHRONOS_MPS2_STD_BOARD_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "")
