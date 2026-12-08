# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(hw_clocksource_sim main.cpp)
target_include_directories(hw_clocksource_sim PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(hw_clocksource_sim PRIVATE chronos::clocksource chronos::timekeeping)
target_compile_features(hw_clocksource_sim PRIVATE cxx_std_20)
chronos_apply_warnings(hw_clocksource_sim)
chronos_apply_sanitizers(hw_clocksource_sim)
add_test(NAME hw_clocksource_sim COMMAND hw_clocksource_sim)
set_tests_properties(hw_clocksource_sim PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "hw_clocksource_sim: PASS")
