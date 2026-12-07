# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# libFuzzer harnesses for the PTP decoder and the port receive path. Built only with
# CHRONOS_BUILD_FUZZ and Clang (preset `fuzz`). The library sources are compiled into each
# harness so they carry coverage instrumentation. Seeds come from linuxptp captures
# (fuzz/ptp/make_corpus.py). Run, for example:
#   build/fuzz/fuzz/ptp/chronos_fuzz_ptp_decode -max_total_time=120 <work-dir> fuzz/ptp/corpus_decode
#   build/fuzz/fuzz/ptp/chronos_fuzz_ptp_port -max_total_time=120 <work-dir> fuzz/ptp/corpus_port

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR NOT TARGET chronos::ptp)
    return()
endif()

set(_ptp "${PROJECT_SOURCE_DIR}/src/ptp")
set(_ptp_sources ${_ptp}/message.cpp ${_ptp}/bmca.cpp ${_ptp}/delay.cpp ${_ptp}/correlator.cpp
    ${_ptp}/port.cpp)
foreach(_h decode port)
    add_executable(chronos_fuzz_ptp_${_h} fuzz_ptp_${_h}.cpp ${_ptp_sources})
    target_include_directories(chronos_fuzz_ptp_${_h} PRIVATE ${_ptp}/include)
    target_link_libraries(chronos_fuzz_ptp_${_h} PRIVATE chronos::core chronos::sync)
    target_compile_features(chronos_fuzz_ptp_${_h} PRIVATE cxx_std_20)
    target_compile_options(chronos_fuzz_ptp_${_h} PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1)
    target_link_options(chronos_fuzz_ptp_${_h} PRIVATE -fsanitize=fuzzer,address,undefined)
endforeach()
