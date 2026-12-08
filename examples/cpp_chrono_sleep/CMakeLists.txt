# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(cpp_chrono_sleep main.cpp)
target_include_directories(cpp_chrono_sleep PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(cpp_chrono_sleep PRIVATE chronos::timekeeping)
target_compile_features(cpp_chrono_sleep PRIVATE cxx_std_20)
chronos_apply_warnings(cpp_chrono_sleep)
chronos_apply_sanitizers(cpp_chrono_sleep)
add_test(NAME cpp_chrono_sleep COMMAND cpp_chrono_sleep)
set_tests_properties(cpp_chrono_sleep PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "cpp_chrono_sleep: PASS")
