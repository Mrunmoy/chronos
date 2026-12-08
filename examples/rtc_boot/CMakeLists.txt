# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(rtc_boot main.cpp)
target_include_directories(rtc_boot PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(rtc_boot PRIVATE chronos::rtc chronos::timekeeping)
target_compile_features(rtc_boot PRIVATE cxx_std_20)
chronos_apply_warnings(rtc_boot)
chronos_apply_sanitizers(rtc_boot)
add_test(NAME rtc_boot COMMAND rtc_boot)
set_tests_properties(rtc_boot PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "rtc_boot: PASS")
