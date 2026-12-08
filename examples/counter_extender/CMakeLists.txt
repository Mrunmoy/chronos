# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(counter_extender main.cpp)
target_include_directories(counter_extender PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(counter_extender PRIVATE chronos::clocksource)
target_compile_features(counter_extender PRIVATE cxx_std_20)
chronos_apply_warnings(counter_extender)
chronos_apply_sanitizers(counter_extender)
add_test(NAME counter_extender COMMAND counter_extender)
set_tests_properties(counter_extender PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "counter_extender: PASS")
