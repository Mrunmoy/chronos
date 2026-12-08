# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(minimal_native main.cpp)
target_include_directories(minimal_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(minimal_native PRIVATE chronos::timekeeping)
target_compile_features(minimal_native PRIVATE cxx_std_20)
chronos_apply_warnings(minimal_native)
chronos_apply_sanitizers(minimal_native)
add_test(NAME minimal_native COMMAND minimal_native)
set_tests_properties(minimal_native PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "minimal_native: PASS")
