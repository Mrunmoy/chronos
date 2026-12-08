# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(threadx_tick main.cpp)
target_include_directories(threadx_tick PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(threadx_tick PRIVATE chronos::timekeeping chronos::timers)
target_compile_features(threadx_tick PRIVATE cxx_std_20)
chronos_apply_warnings(threadx_tick)
chronos_apply_sanitizers(threadx_tick)
add_test(NAME threadx_tick COMMAND threadx_tick)
set_tests_properties(threadx_tick PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "threadx_tick: PASS")
