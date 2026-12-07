# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Installs the current build into a scratch prefix and builds/runs an out-of-tree
# find_package(chronos REQUIRED) consumer against it.

# Instrumented (sanitizer/coverage) archives cannot link into the plain consumer.
if(CMAKE_CROSSCOMPILING OR CHRONOS_ENABLE_SANITIZERS OR CHRONOS_ENABLE_TSAN OR CHRONOS_ENABLE_COVERAGE)
    return()
endif()
set(_prefix "${CMAKE_CURRENT_BINARY_DIR}/prefix")
set(_consumer_build "${CMAKE_CURRENT_BINARY_DIR}/consumer")
add_test(NAME package_install
    COMMAND ${CMAKE_COMMAND} --install "${PROJECT_BINARY_DIR}" --prefix "${_prefix}")
add_test(NAME package_consumer_configure
    COMMAND ${CMAKE_COMMAND} -S "${PROJECT_SOURCE_DIR}/tools/package_consumer" -B "${_consumer_build}"
            -G Ninja -DCMAKE_PREFIX_PATH=${_prefix} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
add_test(NAME package_consumer_build COMMAND ${CMAKE_COMMAND} --build "${_consumer_build}")
add_test(NAME package_consumer_run COMMAND "${_consumer_build}/consumer")
set_tests_properties(package_install PROPERTIES FIXTURES_SETUP chronos_pkg LABELS "package")
set_tests_properties(package_consumer_configure PROPERTIES FIXTURES_REQUIRED chronos_pkg
    FIXTURES_SETUP chronos_pkg_cfg LABELS "package")
set_tests_properties(package_consumer_build PROPERTIES FIXTURES_REQUIRED chronos_pkg_cfg
    FIXTURES_SETUP chronos_pkg_built LABELS "package")
set_tests_properties(package_consumer_run PROPERTIES FIXTURES_REQUIRED chronos_pkg_built LABELS "package")
