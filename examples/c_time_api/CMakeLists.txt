# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(c_time_api main.cpp)
target_include_directories(c_time_api PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(c_time_api PRIVATE chronos::compat chronos::timekeeping)
target_compile_features(c_time_api PRIVATE cxx_std_20)
chronos_apply_warnings(c_time_api)
chronos_apply_sanitizers(c_time_api)
add_test(NAME c_time_api COMMAND c_time_api)
set_tests_properties(c_time_api PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "c_time_api: PASS")
