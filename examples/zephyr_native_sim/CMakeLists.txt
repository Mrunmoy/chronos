# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Zephyr application (not a Chronos host example). Build with:
#   export ZEPHYR_BASE=... ZEPHYR_TOOLCHAIN_VARIANT=host
#   west build -b native_sim examples/zephyr_native_sim -d build-zephyr-ns \
#     -- -DEXTRA_ZEPHYR_MODULES=$PWD
# Or: tools/ci/run_zephyr_native_sim.sh

# West builds this file as the CMake root. Chronos examples/ walks the directory as a
# subdirectory — skip so an exported ZEPHYR_BASE cannot pull Zephyr into host presets.
if(NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    return()
endif()

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(chronos_zephyr_smoke LANGUAGES C CXX)

target_sources(app PRIVATE src/main.cpp)
target_compile_options(app PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=c++20 -fno-exceptions -fno-rtti>)
