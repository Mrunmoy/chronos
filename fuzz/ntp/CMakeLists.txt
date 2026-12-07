# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(STATUS "fuzz/ntp: libFuzzer needs Clang; skipped")
    return()
endif()

add_executable(chronos_fuzz_ntp fuzz_ntp.cpp)
target_link_libraries(chronos_fuzz_ntp PRIVATE chronos::ntp)
chronos_apply_warnings(chronos_fuzz_ntp)
chronos_apply_sanitizers(chronos_fuzz_ntp)
target_compile_options(chronos_fuzz_ntp PRIVATE -fsanitize=fuzzer)
target_link_options(chronos_fuzz_ntp PRIVATE -fsanitize=fuzzer)

add_executable(chronos_fuzz_nts fuzz_nts.cpp)
target_link_libraries(chronos_fuzz_nts PRIVATE chronos::ntp)
chronos_apply_warnings(chronos_fuzz_nts)
chronos_apply_sanitizers(chronos_fuzz_nts)
target_compile_options(chronos_fuzz_nts PRIVATE -fsanitize=fuzzer)
target_link_options(chronos_fuzz_nts PRIVATE -fsanitize=fuzzer)
