# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(discipline_servo main.cpp)
target_include_directories(discipline_servo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(discipline_servo PRIVATE chronos::discipline chronos::timekeeping)
target_compile_features(discipline_servo PRIVATE cxx_std_20)
chronos_apply_warnings(discipline_servo)
chronos_apply_sanitizers(discipline_servo)
add_test(NAME discipline_servo COMMAND discipline_servo)
set_tests_properties(discipline_servo PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "discipline_servo: PASS")
