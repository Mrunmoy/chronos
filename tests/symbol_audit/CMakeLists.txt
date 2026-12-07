# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Allocation / exception / RTTI audit of every compiled Chronos library plus a probe object that
# includes every public header of the enabled modules (so header-only templates are covered).
# Host builds register it as the `symbol_audit` test (label audit); bare-metal builds (added
# from the top-level CMakeLists.txt) run it as part of the build.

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
# <module>_instantiations.inc: header templates of that module, added when it is enabled.
foreach(_m IN ITEMS discipline ntp compat)
    if(TARGET chronos_${_m})
        string(APPEND _instantiations "#include \"${CMAKE_CURRENT_SOURCE_DIR}/${_m}_instantiations.inc\"\n")
    endif()
endforeach()
file(WRITE "${_probe}.in" "// Generated: includes every public header of the enabled modules.\n${_probe_includes}\n${_instantiations}")
configure_file("${_probe}.in" "${_probe}" COPYONLY)
add_library(chronos_header_probe OBJECT "${_probe}")
target_link_libraries(chronos_header_probe PRIVATE ${_probe_deps})
chronos_apply_warnings(chronos_header_probe)
target_compile_options(chronos_header_probe PRIVATE -fno-exceptions -fno-rtti -O2)

if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    # Bare-metal builds audit as part of the build (no test runner), so allocation, exceptions,
    # RTTI or libatomic calls (e.g. 64-bit atomics on Cortex-M) fail every ARM preset; the probe
    # covers header-only templates compiled for the target core.
    add_custom_target(chronos_target_symbol_audit ALL
        COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/audit/check_symbols.py"
                --nm "${CMAKE_NM}" ${_archives} $<TARGET_OBJECTS:chronos_header_probe>
        COMMENT "Auditing Chronos archives and header templates for allocation, exceptions, RTTI and libatomic calls"
        VERBATIM)
    add_dependencies(chronos_target_symbol_audit ${_modules} chronos_header_probe)
else()
    add_test(NAME symbol_audit
        COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/audit/check_symbols.py"
                --nm "${CMAKE_NM}" ${_archives} $<TARGET_OBJECTS:chronos_header_probe>)
    set_tests_properties(symbol_audit PROPERTIES LABELS "audit")

    # CHR-CAL-006: calendar must not ship or link a time-zone database.
    set(_calendar_archives "")
    if(TARGET chronos_calendar)
        list(APPEND _calendar_archives "$<TARGET_FILE:chronos_calendar>")
    endif()
    add_test(NAME calendar_no_tzdb
        COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/audit/check_no_tzdb.py"
                --nm "${CMAKE_NM}" ${_calendar_archives})
    set_tests_properties(calendar_no_tzdb PROPERTIES LABELS "audit;calendar")
endif()
