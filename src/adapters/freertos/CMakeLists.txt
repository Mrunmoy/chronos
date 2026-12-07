# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# FreeRTOS adapter: built when the integrator provides a FreeRTOS kernel target
# (`freertos_kernel`, from FreeRTOS-Kernel's own CMake with their `freertos_config`), or, for
# Chronos' own host tests, when CHRONOS_FREERTOS_KERNEL_DIR points at a FreeRTOS-Kernel checkout
# (the POSIX/Linux simulator port is then built with tests/FreeRTOSConfig.h).

set(CHRONOS_FREERTOS_KERNEL_DIR "" CACHE PATH "FreeRTOS-Kernel checkout for the FreeRTOS adapter tests")

if(NOT TARGET freertos_kernel AND CHRONOS_FREERTOS_KERNEL_DIR AND CHRONOS_BUILD_TESTS
   AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(freertos_config INTERFACE)
    target_include_directories(freertos_config SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/tests/config")
    set(FREERTOS_PORT GCC_POSIX CACHE STRING "FreeRTOS port")
    add_subdirectory("${CHRONOS_FREERTOS_KERNEL_DIR}" freertos_kernel EXCLUDE_FROM_ALL)
    # Kernel sources are third-party C: no Chronos warning policy, no sanitizer mismatch.
    chronos_apply_sanitizers(freertos_kernel)
    set(_chronos_freertos_tests ON)
endif()

if(NOT TARGET freertos_kernel)
    return()
endif()

# Not a chronos_add_module() target: it depends on the integrator's kernel target, which is
# outside Chronos' export set, so it is neither installed nor part of the header probe.
add_library(chronos_adapter_freertos STATIC freertos_adapter.cpp)
add_library(chronos::adapter_freertos ALIAS chronos_adapter_freertos)
target_include_directories(chronos_adapter_freertos PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(chronos_adapter_freertos PUBLIC chronos::timekeeping freertos_kernel)
# Kernel headers are third-party C (old-style casts in macros): consume them as system headers.
get_target_property(_freertos_includes freertos_kernel INTERFACE_INCLUDE_DIRECTORIES)
if(_freertos_includes)
    target_include_directories(chronos_adapter_freertos SYSTEM PUBLIC ${_freertos_includes})
endif()
foreach(_dep freertos_kernel_port_headers freertos_kernel_include)
    if(TARGET ${_dep})
        get_target_property(_inc ${_dep} INTERFACE_INCLUDE_DIRECTORIES)
        if(_inc)
            target_include_directories(chronos_adapter_freertos SYSTEM PUBLIC ${_inc})
        endif()
    endif()
endforeach()
chronos_apply_warnings(chronos_adapter_freertos)
chronos_apply_library_flags(chronos_adapter_freertos)

if(_chronos_freertos_tests)
    add_subdirectory(tests)
endif()
