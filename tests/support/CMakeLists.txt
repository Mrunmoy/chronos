# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

add_library(chronos_test_support INTERFACE)
target_include_directories(chronos_test_support INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(chronos_test_support INTERFACE chronos::core chronos::clocksource)
add_library(chronos::test_support ALIAS chronos_test_support)
