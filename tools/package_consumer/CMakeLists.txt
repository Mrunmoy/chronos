# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Out-of-tree consumer used to validate the installed CMake package.

cmake_minimum_required(VERSION 3.22)
project(chronos_package_consumer LANGUAGES CXX)
find_package(chronos REQUIRED COMPONENTS timekeeping timers timers_tickless)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE chronos::timekeeping chronos::timers_tickless)
target_compile_features(consumer PRIVATE cxx_std_20)
