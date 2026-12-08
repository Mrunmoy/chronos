# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(daq_timestamp main.cpp)
target_include_directories(daq_timestamp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(daq_timestamp PRIVATE chronos::timekeeping chronos::clocksource)
target_compile_features(daq_timestamp PRIVATE cxx_std_20)
chronos_apply_warnings(daq_timestamp)
chronos_apply_sanitizers(daq_timestamp)
add_test(NAME daq_timestamp COMMAND daq_timestamp)
set_tests_properties(daq_timestamp PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "daq_timestamp: PASS")
