# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(ptp_bmca main.cpp)
target_include_directories(ptp_bmca PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(ptp_bmca PRIVATE chronos::ptp)
target_compile_features(ptp_bmca PRIVATE cxx_std_20)
chronos_apply_warnings(ptp_bmca)
chronos_apply_sanitizers(ptp_bmca)
add_test(NAME ptp_bmca COMMAND ptp_bmca)
set_tests_properties(ptp_bmca PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "ptp_bmca: PASS")
