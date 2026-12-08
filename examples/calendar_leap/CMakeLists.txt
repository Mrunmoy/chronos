# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(calendar_leap main.cpp)
target_include_directories(calendar_leap PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(calendar_leap PRIVATE chronos::calendar)
target_compile_features(calendar_leap PRIVATE cxx_std_20)
chronos_apply_warnings(calendar_leap)
chronos_apply_sanitizers(calendar_leap)
add_test(NAME calendar_leap COMMAND calendar_leap)
set_tests_properties(calendar_leap PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "calendar_leap: PASS")
