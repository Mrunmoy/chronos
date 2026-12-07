# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Negative compilation tests: code that mixes clock domains must not compile.

set(_src "${CMAKE_CURRENT_SOURCE_DIR}/domain_mixing.cpp")
set(_inc "-I$<JOIN:$<TARGET_PROPERTY:chronos_core,INTERFACE_INCLUDE_DIRECTORIES>,;-I>")
foreach(_case CONTROL SUBTRACT_ACROSS_DOMAINS COMPARE_ACROSS_DOMAINS ASSIGN_ACROSS_DOMAINS
              TICKS_AS_DURATION)
    string(TOLOWER "${_case}" _name)
    add_test(NAME compile_fail.${_name}
        COMMAND ${CMAKE_CXX_COMPILER} -std=c++20 -fsyntax-only "${_inc}" -DCHRONOS_CASE_${_case} "${_src}"
        COMMAND_EXPAND_LISTS)
    set_tests_properties(compile_fail.${_name} PROPERTIES LABELS "compile_fail")
    if(NOT _case STREQUAL "CONTROL")
        set_tests_properties(compile_fail.${_name} PROPERTIES WILL_FAIL TRUE)
    endif()
endforeach()
