# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_core_tests
    SOURCES test_u128.cpp test_arithmetic.cpp test_seqlock.cpp test_time.cpp test_civil.cpp
    DEPS chronos::core
    LABELS core)
target_include_directories(chronos_core_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/vectors")

# Same tests with the portable 128-bit path forced, as used on targets without __int128.
chronos_add_test(chronos_core_portable_u128_tests
    SOURCES test_u128.cpp test_arithmetic.cpp
    DEPS chronos::core
    LABELS core)
target_include_directories(chronos_core_portable_u128_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/vectors")
if(TARGET chronos_core_portable_u128_tests)
    target_compile_definitions(chronos_core_portable_u128_tests PRIVATE CHRONOS_PORTABLE_U128)
endif()
