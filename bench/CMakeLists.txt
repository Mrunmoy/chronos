# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Host micro-benchmarks (CHRONOS_BUILD_BENCHMARKS=ON, preset `bench`). Not tests: run them with
# tools/ci/run_benchmarks.sh, which collects every benchmark's markdown table.

if(CMAKE_CROSSCOMPILING)
    return()
endif()

function(chronos_add_bench name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_features(${name} PRIVATE cxx_std_20)
    chronos_apply_warnings(${name})
endfunction()

if(TARGET chronos::timekeeping)
    chronos_add_bench(chronos_bench_clock bench_clock.cpp chronos::timekeeping)
endif()
if(TARGET chronos::timers)
    chronos_add_bench(chronos_bench_timer_ops bench_timer_ops.cpp chronos::timers)
endif()

chronos_add_bench(chronos_bench_codecs bench_codecs.cpp chronos::core)
foreach(_m ntp ptp calendar gnss)
    string(TOUPPER ${_m} _M)
    if(TARGET chronos::${_m})
        target_link_libraries(chronos_bench_codecs PRIVATE chronos::${_m})
        target_compile_definitions(chronos_bench_codecs PRIVATE CHRONOS_BENCH_HAS_${_M}=1)
    else()
        target_compile_definitions(chronos_bench_codecs PRIVATE CHRONOS_BENCH_HAS_${_M}=0)
    endif()
endforeach()
