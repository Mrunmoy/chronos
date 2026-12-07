# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# libFuzzer harness for the gnss NMEA framer, parser and time-label converter.
# Run: build/fuzz/fuzz/gnss/chronos_fuzz_gnss_nmea -max_total_time=300 <corpus-dir>

if(NOT CHRONOS_WITH_GNSS OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    return()
endif()

add_executable(chronos_fuzz_gnss_nmea fuzz_nmea.cpp)
target_link_libraries(chronos_fuzz_gnss_nmea PRIVATE chronos::gnss)
target_compile_options(chronos_fuzz_gnss_nmea PRIVATE -fsanitize=fuzzer)
target_link_options(chronos_fuzz_gnss_nmea PRIVATE -fsanitize=fuzzer)
chronos_apply_warnings(chronos_fuzz_gnss_nmea)
chronos_apply_sanitizers(chronos_fuzz_gnss_nmea)
# The library itself must carry coverage instrumentation for guided fuzzing.
if(TARGET chronos_gnss)
    target_compile_options(chronos_gnss PRIVATE -fsanitize=fuzzer-no-link)
endif()
