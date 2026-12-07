# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

# One process per scheduler run: the POSIX port's vTaskEndScheduler() does not allow a restart.
add_executable(chronos_freertos_posix_test freertos_posix_test.cpp)
target_link_libraries(chronos_freertos_posix_test PRIVATE chronos::adapter_freertos chronos::adapter_linux)
target_compile_features(chronos_freertos_posix_test PRIVATE cxx_std_20)
chronos_apply_sanitizers(chronos_freertos_posix_test)
foreach(_mode critical mutex)
    add_test(NAME freertos_posix_${_mode} COMMAND chronos_freertos_posix_test ${_mode})
    set_tests_properties(freertos_posix_${_mode} PROPERTIES
        LABELS "adapters;platform;freertos" TIMEOUT 60
        PASS_REGULAR_EXPRESSION "CHRONOS-FREERTOS PASS" FAIL_REGULAR_EXPRESSION "FAIL")
endforeach()
