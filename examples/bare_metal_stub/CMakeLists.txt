# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

if(CMAKE_CROSSCOMPILING)
    return()
endif()

add_executable(bare_metal_stub main.cpp)
target_include_directories(bare_metal_stub PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../common")
target_link_libraries(bare_metal_stub PRIVATE chronos::timekeeping)
target_compile_features(bare_metal_stub PRIVATE cxx_std_20)
chronos_apply_warnings(bare_metal_stub)
chronos_apply_sanitizers(bare_metal_stub)
add_test(NAME bare_metal_stub COMMAND bare_metal_stub)
set_tests_properties(bare_metal_stub PROPERTIES LABELS "example"
    PASS_REGULAR_EXPRESSION "bare_metal_stub: PASS")
