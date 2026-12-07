# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# libFuzzer harness for the calendar parsers. Built only with CHRONOS_BUILD_FUZZ and Clang
# (preset `fuzz`). The library sources are compiled into the harness so they carry coverage
# instrumentation. Run, for example:
#   build/fuzz/fuzz/calendar/chronos_fuzz_calendar -max_total_time=300 \
#       -dict=fuzz/calendar/calendar.dict <work-corpus-dir> fuzz/calendar/corpus

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR NOT TARGET chronos::calendar)
    return()
endif()

set(_cal "${PROJECT_SOURCE_DIR}/src/calendar")
add_executable(chronos_fuzz_calendar
    fuzz_calendar_parsers.cpp
    ${_cal}/sha1.cpp ${_cal}/leap_file.cpp ${_cal}/rfc3339.cpp)
target_include_directories(chronos_fuzz_calendar PRIVATE ${_cal}/include)
target_link_libraries(chronos_fuzz_calendar PRIVATE chronos::core)
target_compile_features(chronos_fuzz_calendar PRIVATE cxx_std_20)
target_compile_options(chronos_fuzz_calendar PRIVATE
    -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1)
target_link_options(chronos_fuzz_calendar PRIVATE -fsanitize=fuzzer,address,undefined)
