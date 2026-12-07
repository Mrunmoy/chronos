# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

include_guard(GLOBAL)
include(CMakePackageConfigHelpers)

install(EXPORT chronos-targets NAMESPACE chronos:: DESTINATION lib/cmake/chronos)
configure_package_config_file(
    "${CMAKE_CURRENT_LIST_DIR}/chronosConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/chronosConfig.cmake"
    INSTALL_DESTINATION lib/cmake/chronos)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/chronosConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/chronosConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/chronosConfigVersion.cmake"
    DESTINATION lib/cmake/chronos)
