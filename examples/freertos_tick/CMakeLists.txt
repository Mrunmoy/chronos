# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(freertos_tick main.cpp)
target_include_directories(freertos_tick PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(freertos_tick PRIVATE chronos::timekeeping chronos::timers)
target_compile_features(freertos_tick PRIVATE cxx_std_20)
chronos_apply_warnings(freertos_tick)
chronos_apply_sanitizers(freertos_tick)
add_test(NAME freertos_tick COMMAND freertos_tick)
set_tests_properties(freertos_tick PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "freertos_tick: PASS")
