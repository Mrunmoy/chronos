# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# AArch64 Linux cross build; tests execute under qemu-aarch64 (use the Nix "aarch64" shell).

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-unknown-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-unknown-linux-gnu-g++)
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-aarch64 -L $ENV{CHRONOS_AARCH64_SYSROOT})
if(DEFINED ENV{CHRONOS_AARCH64_GTEST_DEV})
    list(APPEND CMAKE_PREFIX_PATH "$ENV{CHRONOS_AARCH64_GTEST_DEV}" "$ENV{CHRONOS_AARCH64_GTEST}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
