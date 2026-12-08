# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(installed_package main.cpp)
target_include_directories(installed_package PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(installed_package PRIVATE chronos::timekeeping chronos::timers_tickless)
target_compile_features(installed_package PRIVATE cxx_std_20)
chronos_apply_warnings(installed_package)
chronos_apply_sanitizers(installed_package)
add_test(NAME installed_package COMMAND installed_package)
set_tests_properties(installed_package PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "installed_package: PASS")
