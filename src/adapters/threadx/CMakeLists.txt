# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# ThreadX adapter: built when the integrator provides a `threadx` kernel target (Eclipse ThreadX's
# own CMake, with their port and tx_user.h), or, for Chronos' own host tests, when
# CHRONOS_THREADX_DIR points at an Eclipse ThreadX checkout (the linux/gnu simulation port is
# then built with the default tx_user.h).

set(CHRONOS_THREADX_DIR "" CACHE PATH "Eclipse ThreadX checkout for the ThreadX adapter tests")

if(NOT TARGET threadx AND CHRONOS_THREADX_DIR AND CHRONOS_BUILD_TESTS
   AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(THREADX_ARCH linux)
    set(THREADX_TOOLCHAIN gnu)
    add_subdirectory("${CHRONOS_THREADX_DIR}" threadx EXCLUDE_FROM_ALL)
    set(_chronos_threadx_tests ON)
endif()

if(NOT TARGET threadx)
    return()
endif()

# Not a chronos_add_module() target: it depends on the integrator's kernel target, which is
# outside Chronos' export set, so it is neither installed nor part of the header probe.
add_library(chronos_adapter_threadx STATIC threadx_adapter.cpp)
add_library(chronos::adapter_threadx ALIAS chronos_adapter_threadx)
target_include_directories(chronos_adapter_threadx PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(chronos_adapter_threadx PUBLIC chronos::timekeeping threadx)
chronos_apply_warnings(chronos_adapter_threadx)
chronos_apply_library_flags(chronos_adapter_threadx)

if(_chronos_threadx_tests)
    add_subdirectory(tests)
endif()
