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
option(CHRONOS_FREESTANDING
    "Build core libraries with -ffreestanding and chronos duration/time_point shim (no <chrono>)"
    OFF)
if(CHRONOS_FREESTANDING)
    add_compile_definitions(CHRONOS_FREESTANDING=1)
    add_compile_options(-ffreestanding)
    # Freestanding core qualification: no host tests/examples/fuzz by default.
    set(CHRONOS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CHRONOS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CHRONOS_BUILD_FUZZ OFF CACHE BOOL "" FORCE)
    set(CHRONOS_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
endif()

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

# Bare-metal builds audit every library archive and the header-template probe as part of the
# build (host builds do it in the symbol_audit test, added with the other tests).
if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    add_subdirectory(tests/symbol_audit)
endif()

include(chronos_install)
chronos_print_configuration()
