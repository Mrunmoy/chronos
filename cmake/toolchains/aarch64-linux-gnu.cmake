# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# AArch64 Linux cross build; tests execute under qemu-aarch64.
#
# Works with either toolchain naming:
#   Nix "aarch64" shell:  aarch64-unknown-linux-gnu-*, sysroot/GTest from CHRONOS_AARCH64_* env vars
#   Debian/Ubuntu apt:    aarch64-linux-gnu-*, sysroot /usr/aarch64-linux-gnu, GTest from
#                         tools/setup/build-cross-gtest.sh (default prefix /opt/chronos/aarch64)
# Override with -DCHRONOS_AARCH64_PREFIX=<triplet>- and -DCHRONOS_AARCH64_SYSROOT=<dir>.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

if(NOT CHRONOS_AARCH64_PREFIX)
    find_program(_chronos_nix_gxx aarch64-unknown-linux-gnu-g++)
    if(_chronos_nix_gxx)
        set(CHRONOS_AARCH64_PREFIX "aarch64-unknown-linux-gnu-")
    else()
        set(CHRONOS_AARCH64_PREFIX "aarch64-linux-gnu-")
    endif()
endif()
set(CHRONOS_AARCH64_PREFIX "${CHRONOS_AARCH64_PREFIX}" CACHE STRING "AArch64 cross tool prefix")

if(NOT CHRONOS_AARCH64_SYSROOT)
    if(DEFINED ENV{CHRONOS_AARCH64_SYSROOT})
        set(CHRONOS_AARCH64_SYSROOT "$ENV{CHRONOS_AARCH64_SYSROOT}")
    elseif(EXISTS /usr/aarch64-linux-gnu)
        set(CHRONOS_AARCH64_SYSROOT /usr/aarch64-linux-gnu)
    endif()
endif()
set(CHRONOS_AARCH64_SYSROOT "${CHRONOS_AARCH64_SYSROOT}" CACHE PATH "Runtime root for qemu-aarch64 -L")

set(CMAKE_C_COMPILER ${CHRONOS_AARCH64_PREFIX}gcc)
set(CMAKE_CXX_COMPILER ${CHRONOS_AARCH64_PREFIX}g++)
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-aarch64 -L ${CHRONOS_AARCH64_SYSROOT})

if(DEFINED ENV{CHRONOS_AARCH64_GTEST_DEV})
    list(APPEND CMAKE_PREFIX_PATH "$ENV{CHRONOS_AARCH64_GTEST_DEV}" "$ENV{CHRONOS_AARCH64_GTEST}")
endif()
set(CHRONOS_AARCH64_GTEST_PREFIX "/opt/chronos/aarch64" CACHE PATH "Cross-built GTest prefix (apt setup)")
if(EXISTS "${CHRONOS_AARCH64_GTEST_PREFIX}")
    list(APPEND CMAKE_PREFIX_PATH "${CHRONOS_AARCH64_GTEST_PREFIX}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
