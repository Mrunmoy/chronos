# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# libFuzzer harnesses: NMEA framer/parser/time-label converter (nmea) and the PPS engine,
# pulse matcher and reference state machines (pps).
# Run: build/fuzz/fuzz/gnss/chronos_fuzz_gnss_<nmea|pps> -max_total_time=300 <corpus-dir>

if(NOT CHRONOS_WITH_GNSS OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    return()
endif()

foreach(_h nmea pps)
    add_executable(chronos_fuzz_gnss_${_h} fuzz_${_h}.cpp)
    target_link_libraries(chronos_fuzz_gnss_${_h} PRIVATE chronos::gnss)
    target_compile_options(chronos_fuzz_gnss_${_h} PRIVATE -fsanitize=fuzzer)
    target_link_options(chronos_fuzz_gnss_${_h} PRIVATE -fsanitize=fuzzer)
    chronos_apply_warnings(chronos_fuzz_gnss_${_h})
    chronos_apply_sanitizers(chronos_fuzz_gnss_${_h})
endforeach()
# The library itself must carry coverage instrumentation for guided fuzzing.
if(TARGET chronos_gnss)
    target_compile_options(chronos_gnss PRIVATE -fsanitize=fuzzer-no-link)
endif()
