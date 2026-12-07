# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# ARM bare-metal cross build with the GNU Arm Embedded toolchain (arm-none-eabi-*).
# Select the core with -DCHRONOS_ARM_CPU=<cortex-m0plus|cortex-m4|cortex-m7|cortex-a9>.
# Library modules build freestanding-friendly; host unit tests are not built for this target.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_CXX_COMPILER arm-none-eabi-g++)
set(CMAKE_ASM_COMPILER arm-none-eabi-gcc)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CHRONOS_ARM_CPU "cortex-m4" CACHE STRING "Target core")
set_property(CACHE CHRONOS_ARM_CPU PROPERTY STRINGS cortex-m0plus cortex-m4 cortex-m7 cortex-a9)

if(CHRONOS_ARM_CPU STREQUAL "cortex-m0plus")
    set(_flags "-mcpu=cortex-m0plus -mthumb -mfloat-abi=soft")
elseif(CHRONOS_ARM_CPU STREQUAL "cortex-m4")
    set(_flags "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
elseif(CHRONOS_ARM_CPU STREQUAL "cortex-m7")
    set(_flags "-mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard")
elseif(CHRONOS_ARM_CPU STREQUAL "cortex-a9")
    set(_flags "-mcpu=cortex-a9 -marm -mfpu=vfpv3-d16 -mfloat-abi=hard")
else()
    message(FATAL_ERROR "Unsupported CHRONOS_ARM_CPU '${CHRONOS_ARM_CPU}'")
endif()

set(CMAKE_C_FLAGS_INIT "${_flags} -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_INIT "${_flags} -ffunction-sections -fdata-sections -fno-threadsafe-statics")
set(CMAKE_ASM_FLAGS_INIT "${_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_flags} -Wl,--gc-sections")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
