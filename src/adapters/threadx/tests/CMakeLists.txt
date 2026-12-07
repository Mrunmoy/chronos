# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

# Not under TSan: the ThreadX Linux port schedules by suspending pthreads with signals, which
# ThreadSanitizer cannot model.
if(CHRONOS_ENABLE_TSAN)
    return()
endif()

# One process per kernel run: tx_kernel_enter() does not return.
add_executable(chronos_threadx_linux_test threadx_linux_test.cpp)
target_link_libraries(chronos_threadx_linux_test PRIVATE chronos::adapter_threadx chronos::adapter_linux)
target_compile_features(chronos_threadx_linux_test PRIVATE cxx_std_20)
chronos_apply_sanitizers(chronos_threadx_linux_test)
foreach(_mode interrupt mutex)
    add_test(NAME threadx_linux_${_mode} COMMAND chronos_threadx_linux_test ${_mode})
    set_tests_properties(threadx_linux_${_mode} PROPERTIES
        LABELS "adapters;platform;threadx" TIMEOUT 60
        PASS_REGULAR_EXPRESSION "CHRONOS-THREADX PASS" FAIL_REGULAR_EXPRESSION "FAIL")
endforeach()
