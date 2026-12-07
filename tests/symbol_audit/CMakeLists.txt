# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Allocation / exception / RTTI audit of every compiled Chronos library plus a probe object that
# includes every public header of the enabled modules (so header-only templates are covered).

find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND)
    return()
endif()

get_property(_modules GLOBAL PROPERTY CHRONOS_MODULE_TARGETS)
set(_archives "")
set(_probe_includes "")
set(_probe_deps "")
foreach(_t IN LISTS _modules)
    get_target_property(_type ${_t} TYPE)
    if(_type STREQUAL "STATIC_LIBRARY")
        list(APPEND _archives "$<TARGET_FILE:${_t}>")
    endif()
    get_target_property(_src ${_t} SOURCE_DIR)
    file(GLOB_RECURSE _hdrs "${_src}/include/*.hpp")
    foreach(_h IN LISTS _hdrs)
        string(APPEND _probe_includes "#include \"${_h}\"\n")
    endforeach()
    list(APPEND _probe_deps ${_t})
endforeach()

set(_probe "${CMAKE_CURRENT_BINARY_DIR}/header_probe.cpp")
set(_instantiations "#include \"${CMAKE_CURRENT_SOURCE_DIR}/template_instantiations.inc\"\n")
if(TARGET chronos_timers_tickless)
    string(APPEND _instantiations "#include \"${CMAKE_CURRENT_SOURCE_DIR}/timers_instantiations.inc\"\n")
endif()
file(WRITE "${_probe}.in" "// Generated: includes every public header of the enabled modules.\n${_probe_includes}\n${_instantiations}")
configure_file("${_probe}.in" "${_probe}" COPYONLY)
add_library(chronos_header_probe OBJECT "${_probe}")
target_link_libraries(chronos_header_probe PRIVATE ${_probe_deps})
chronos_apply_warnings(chronos_header_probe)
target_compile_options(chronos_header_probe PRIVATE -fno-exceptions -fno-rtti -O2)

add_test(NAME symbol_audit
    COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/audit/check_symbols.py"
            --nm "${CMAKE_NM}" ${_archives} $<TARGET_OBJECTS:chronos_header_probe>)
set_tests_properties(symbol_audit PROPERTIES LABELS "audit")
