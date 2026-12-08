# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(tickless main.cpp)
target_include_directories(tickless PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(tickless PRIVATE chronos::timers_tickless chronos::timekeeping)
target_compile_features(tickless PRIVATE cxx_std_20)
chronos_apply_warnings(tickless)
chronos_apply_sanitizers(tickless)
add_test(NAME tickless COMMAND tickless)
set_tests_properties(tickless PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "tickless: PASS")
