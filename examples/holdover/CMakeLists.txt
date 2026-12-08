# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(holdover main.cpp)
target_include_directories(holdover PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(holdover PRIVATE chronos::discipline chronos::timekeeping)
target_compile_features(holdover PRIVATE cxx_std_20)
chronos_apply_warnings(holdover)
chronos_apply_sanitizers(holdover)
add_test(NAME holdover COMMAND holdover)
set_tests_properties(holdover PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "holdover: PASS")
