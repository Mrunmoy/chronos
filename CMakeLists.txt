# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

cmake_minimum_required(VERSION 3.22)
project(chronos VERSION 0.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(chronos)
include(chronos_profiles)

option(CHRONOS_BUILD_TESTS "Build host unit tests" ${PROJECT_IS_TOP_LEVEL})
option(CHRONOS_BUILD_EXAMPLES "Build examples" ${PROJECT_IS_TOP_LEVEL})
option(CHRONOS_BUILD_FUZZ "Build libFuzzer harnesses (Clang)" OFF)
option(CHRONOS_BUILD_BENCHMARKS "Build host benchmarks" OFF)
option(CHRONOS_ENABLE_SANITIZERS "ASan + UBSan" OFF)
option(CHRONOS_ENABLE_TSAN "ThreadSanitizer" OFF)
option(CHRONOS_ENABLE_COVERAGE "gcov instrumentation" OFF)
option(CHRONOS_WERROR "Treat warnings as errors" ON)

# Cross builds run tests only when an emulator is configured (e.g. qemu-aarch64).
if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    set(CHRONOS_BUILD_TESTS OFF)
endif()

if(CHRONOS_BUILD_TESTS)
    enable_testing()
    find_package(GTest REQUIRED)
endif()

if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests/support)
endif()
add_subdirectory(src)

if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
if(CHRONOS_BUILD_EXAMPLES)
    # Cross-built examples register QEMU tests even when host unit tests are off.
    if(CMAKE_CROSSCOMPILING)
        enable_testing()
    endif()
    add_subdirectory(examples)
endif()
if(CHRONOS_BUILD_FUZZ)
    add_subdirectory(fuzz)
endif()
if(CHRONOS_BUILD_BENCHMARKS)
    add_subdirectory(bench)
endif()

# Bare-metal builds audit every library archive as part of the build (host builds do it in the
# symbol_audit test), so allocation, exceptions, RTTI or libatomic calls fail every ARM preset.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    get_property(_chronos_targets GLOBAL PROPERTY CHRONOS_MODULE_TARGETS)
    set(_chronos_archives "")
    foreach(_t IN LISTS _chronos_targets)
        get_target_property(_type ${_t} TYPE)
        if(_type STREQUAL "STATIC_LIBRARY")
            list(APPEND _chronos_archives "$<TARGET_FILE:${_t}>")
        endif()
    endforeach()
    if(Python3_Interpreter_FOUND AND _chronos_archives)
        add_custom_target(chronos_target_symbol_audit ALL
            COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/audit/check_symbols.py"
                    --nm "${CMAKE_NM}" ${_chronos_archives}
            COMMENT "Auditing Chronos archives for allocation, exceptions, RTTI and libatomic calls"
            VERBATIM)
        add_dependencies(chronos_target_symbol_audit ${_chronos_targets})
    endif()
endif()

include(chronos_install)
chronos_print_configuration()
