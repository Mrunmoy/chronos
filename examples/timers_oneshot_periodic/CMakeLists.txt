# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(timers_oneshot_periodic main.cpp)
target_include_directories(timers_oneshot_periodic PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(timers_oneshot_periodic PRIVATE chronos::timers chronos::timekeeping)
target_compile_features(timers_oneshot_periodic PRIVATE cxx_std_20)
chronos_apply_warnings(timers_oneshot_periodic)
chronos_apply_sanitizers(timers_oneshot_periodic)
add_test(NAME timers_oneshot_periodic COMMAND timers_oneshot_periodic)
set_tests_properties(timers_oneshot_periodic PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "timers_oneshot_periodic: PASS")
