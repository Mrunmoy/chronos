# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Bare-metal Cortex-M firmware builds (arm-none-eabi-*, newlib-nano) for the QEMU validation
# firmware. Unlike arm-none-eabi.cmake (library-only presets) this covers every M-profile core
# QEMU emulates and links executables.
#   -DCHRONOS_ARMV_M_CPU=<cortex-m0|cortex-m0plus|cortex-m3|cortex-m4|cortex-m7>

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CHRONOS_ARMV_M_CPU "cortex-m3" CACHE STRING "Target M-profile core")
if(CHRONOS_ARMV_M_CPU MATCHES "^cortex-m(0|0plus|3)$")
    set(_flags "-mcpu=${CHRONOS_ARMV_M_CPU} -mthumb -mfloat-abi=soft")
elseif(CHRONOS_ARMV_M_CPU STREQUAL "cortex-m4")
    set(_flags "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
elseif(CHRONOS_ARMV_M_CPU STREQUAL "cortex-m7")
    set(_flags "-mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard")
else()
    message(FATAL_ERROR "Unsupported CHRONOS_ARMV_M_CPU '${CHRONOS_ARMV_M_CPU}'")
endif()

set(CMAKE_C_FLAGS_INIT "${_flags} -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "${_flags} -ffunction-sections -fdata-sections -fno-threadsafe-statics -fno-exceptions -fno-rtti")
set(CMAKE_ASM_FLAGS_INIT "${_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_flags} -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -nostartfiles")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
