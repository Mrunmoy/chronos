# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(nts_injected main.cpp)
target_include_directories(nts_injected PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(nts_injected PRIVATE chronos::ntp)
target_compile_features(nts_injected PRIVATE cxx_std_20)
chronos_apply_warnings(nts_injected)
chronos_apply_sanitizers(nts_injected)
add_test(NAME nts_injected COMMAND nts_injected)
set_tests_properties(nts_injected PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "nts_injected: PASS")
