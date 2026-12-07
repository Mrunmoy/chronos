# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Standard-mode hook libraries (bare-metal toolchains only; see ../CMakeLists.txt).
#
# Linking one of these makes unmodified code calling time(), gettimeofday(), clock_gettime(),
# std::time(), std::chrono::system_clock/steady_clock::now() and this_thread::sleep_for read
# the clock provider registered with chronos::compat.

option(CHRONOS_COMPAT_LIBSTDCXX_STEADY_WRAP
       "Route libstdc++ steady_clock::now() to Chronos CLOCK_MONOTONIC with ld --wrap when the toolchain's libstdc++ implements it with gettimeofday()" ON)

if(NOT DEFINED CHRONOS_COMPAT_PICOLIBC)
    execute_process(COMMAND ${CMAKE_C_COMPILER} --specs=picolibc.specs -E -dM -include picolibc.h
                            -x c /dev/null
                    OUTPUT_VARIABLE _picolibc_macros ERROR_QUIET RESULT_VARIABLE _picolibc_rc)
    if(_picolibc_rc EQUAL 0 AND _picolibc_macros MATCHES "__PICOLIBC__")
        set(_picolibc_default ON)
    else()
        set(_picolibc_default OFF)
    endif()
    option(CHRONOS_COMPAT_PICOLIBC "Build chronos::compat_picolibc" ${_picolibc_default})
endif()

# newlib and picolibc declare clock_gettime()/nanosleep() and CLOCK_MONOTONIC only when the
# platform advertises these POSIX options; with the hook library linked, it provides them.
# _POSIX_REALTIME_SIGNALS exposes struct sigevent / SIGEV_* in newlib <sys/signal.h>,
# which timer_create's declaration in <time.h> forward-references.
set(_posix_options _POSIX_TIMERS=1 _POSIX_MONOTONIC_CLOCK=200112L _POSIX_CLOCK_SELECTION=200112L
                   _POSIX_REALTIME_SIGNALS=1)

# Symbols the C library or libstdc++ reference from archives that come after ours on the link
# line: force them to be undefined up front so the archive members are taken from here.
set(_force_common sleep usleep)

# ── newlib / newlib-nano (+ libstdc++) ──────────────────────────

chronos_add_module(compat_newlib
    SOURCES hook_gettimeofday_newlib.cpp hook_clock_gettime.cpp hook_sleep.cpp
    PUBLIC_DEPS chronos::compat)
target_compile_definitions(chronos_compat_newlib PUBLIC ${_posix_options})
set(_force_newlib _gettimeofday ${_force_common})
if(TARGET chronos::timers)
    target_sources(chronos_compat_newlib PRIVATE hook_timer.cpp)
    list(APPEND _force_newlib timer_create timer_delete timer_settime timer_gettime
         timer_getoverrun)
endif()

if(CHRONOS_COMPAT_LIBSTDCXX_STEADY_WRAP)
    # Inspect the libstdc++ this toolchain links for the selected CPU: only wrap when it
    # defines the _V2 steady_clock::now() and its chrono.o does not call clock_gettime.
    separate_arguments(_cxx_flags UNIX_COMMAND "${CMAKE_CXX_FLAGS}")
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} ${_cxx_flags} -print-file-name=libstdc++.a
                    OUTPUT_VARIABLE _libstdcxx OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(_steady_symbol _ZNSt6chrono3_V212steady_clock3nowEv)
    set(_wrap OFF)
    if(EXISTS "${_libstdcxx}")
        execute_process(COMMAND ${CMAKE_NM} -A "${_libstdcxx}" OUTPUT_VARIABLE _nm ERROR_QUIET)
        if(_nm MATCHES "chrono\\.o:[0-9a-f]+ T ${_steady_symbol}" AND
           NOT _nm MATCHES "chrono\\.o: +U (clock_gettime|syscall)")
            set(_wrap ON)
        endif()
    endif()
    if(_wrap)
        target_sources(chronos_compat_newlib PRIVATE hook_libstdcxx_steady_clock.cpp)
        target_link_options(chronos_compat_newlib INTERFACE
            "LINKER:--wrap=${_steady_symbol}")
        list(APPEND _force_newlib __wrap_${_steady_symbol})
        message(STATUS "compat_newlib: steady_clock::now() wrapped (${_libstdcxx})")
    else()
        message(STATUS "compat_newlib: libstdc++ steady_clock not wrapped (${_libstdcxx})")
    endif()
endif()

foreach(_s IN LISTS _force_newlib)
    target_link_options(chronos_compat_newlib INTERFACE "LINKER:-u,${_s}")
endforeach()

# ── picolibc (C only: no libstdc++ is built against picolibc here) ─

if(CHRONOS_COMPAT_PICOLIBC)
    chronos_add_module(compat_picolibc
        SOURCES hook_gettimeofday_picolibc.cpp hook_clock_gettime.cpp hook_sleep.cpp
        PUBLIC_DEPS chronos::compat)
    target_compile_definitions(chronos_compat_picolibc PUBLIC ${_posix_options})
    target_compile_options(chronos_compat_picolibc PUBLIC --specs=picolibc.specs)
    target_link_options(chronos_compat_picolibc INTERFACE --specs=picolibc.specs)
    set(_force_picolibc gettimeofday ${_force_common})
    if(TARGET chronos::timers)
        target_sources(chronos_compat_picolibc PRIVATE hook_timer.cpp)
        list(APPEND _force_picolibc timer_create timer_delete timer_settime timer_gettime
             timer_getoverrun)
    endif()
    foreach(_s IN LISTS _force_picolibc)
        target_link_options(chronos_compat_picolibc INTERFACE "LINKER:-u,${_s}")
    endforeach()
endif()
