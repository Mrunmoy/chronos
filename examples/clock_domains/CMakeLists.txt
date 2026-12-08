# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(clock_domains main.cpp)
target_include_directories(clock_domains PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(clock_domains PRIVATE chronos::timekeeping)
target_compile_features(clock_domains PRIVATE cxx_std_20)
chronos_apply_warnings(clock_domains)
chronos_apply_sanitizers(clock_domains)
add_test(NAME clock_domains COMMAND clock_domains)
set_tests_properties(clock_domains PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "clock_domains: PASS")
