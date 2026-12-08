# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(ntp_sntp main.cpp)
target_include_directories(ntp_sntp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(ntp_sntp PRIVATE chronos::ntp)
target_compile_features(ntp_sntp PRIVATE cxx_std_20)
chronos_apply_warnings(ntp_sntp)
chronos_apply_sanitizers(ntp_sntp)
add_test(NAME ntp_sntp COMMAND ntp_sntp)
set_tests_properties(ntp_sntp PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "ntp_sntp: PASS")
