# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# MPS2 board support for the QEMU examples (object library: the vector table and reset
# handler must always be linked). Each firmware adds one _sbrk policy source itself.

set_source_files_properties(startup.S PROPERTIES LANGUAGE C COMPILE_OPTIONS "-xassembler-with-cpp")
add_library(chronos_example_mps2_board OBJECT startup.S board.cpp syscalls.cpp)
target_include_directories(chronos_example_mps2_board PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(chronos_example_mps2_board PUBLIC chronos::compat_newlib chronos::timekeeping
                      chronos::clockevent)
target_compile_options(chronos_example_mps2_board PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
target_link_options(chronos_example_mps2_board PUBLIC
    -nostartfiles --specs=nano.specs "-T${CMAKE_CURRENT_SOURCE_DIR}/mps2.ld")
set_property(TARGET chronos_example_mps2_board APPEND PROPERTY
    INTERFACE_LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mps2.ld")

# chronos_mps2_firmware(<target> SOURCES ... SBRK <forbidden|arena>)
function(chronos_mps2_firmware target)
    cmake_parse_arguments(ARG "" "SBRK" "SOURCES" ${ARGN})
    add_executable(${target} ${ARG_SOURCES}
        "${CHRONOS_MPS2_BOARD_DIR}/sbrk_${ARG_SBRK}.cpp")
    set_target_properties(${target} PROPERTIES SUFFIX ".elf")
    target_link_libraries(${target} PRIVATE chronos_example_mps2_board)
    target_compile_options(${target} PRIVATE -fno-exceptions -fno-rtti)
    target_link_options(${target} PRIVATE
        "LINKER:-Map=$<TARGET_FILE_DIR:${target}>/${target}.map" "LINKER:--cref")
endfunction()
set(CHRONOS_MPS2_BOARD_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "")
