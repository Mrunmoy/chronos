# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(gnss_pps main.cpp)
target_include_directories(gnss_pps PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(gnss_pps PRIVATE chronos::gnss)
target_compile_features(gnss_pps PRIVATE cxx_std_20)
chronos_apply_warnings(gnss_pps)
chronos_apply_sanitizers(gnss_pps)
add_test(NAME gnss_pps COMMAND gnss_pps)
set_tests_properties(gnss_pps PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "gnss_pps: PASS")
