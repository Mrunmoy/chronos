# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy

# Loopback interoperability with chronyd and ntpd. Off by default: needs the daemons, root (ntpd
# binds port 123) and ~1 minute. Tests skip themselves when a daemon is absent.
option(CHRONOS_INTEROP_TESTS "Build NTP interop tests against chronyd/ntpd" OFF)
if(NOT CHRONOS_INTEROP_TESTS OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    return()
endif()

# Own target (not chronos_add_test) so the daemon tests run serially and only under "interop".
add_executable(chronos_ntp_interop_tests test_interop.cpp)
target_link_libraries(chronos_ntp_interop_tests PRIVATE chronos::ntp GTest::gtest GTest::gtest_main)
target_compile_features(chronos_ntp_interop_tests PRIVATE cxx_std_20)
chronos_apply_warnings(chronos_ntp_interop_tests)
chronos_apply_sanitizers(chronos_ntp_interop_tests)
include(GoogleTest)
gtest_discover_tests(chronos_ntp_interop_tests DISCOVERY_TIMEOUT 120 DISCOVERY_MODE PRE_TEST
    PROPERTIES LABELS interop RUN_SERIAL TRUE TIMEOUT 120)

# ntpd as a client needs two non-loopback local addresses (it uses port 123 at both ends and
# rejects 127/8 servers); they are added only inside a private network namespace, so the host's
# network configuration is untouched.
find_program(CHRONOS_UNSHARE unshare)
find_program(CHRONOS_IP ip)
if(CHRONOS_UNSHARE AND CHRONOS_IP)
    add_test(NAME ntp_interop_ntpd_client_netns
        COMMAND ${CHRONOS_UNSHARE} -n sh -c
            "${CHRONOS_IP} link set lo up && ${CHRONOS_IP} addr add 10.200.0.1/32 dev lo && ${CHRONOS_IP} addr add 10.200.0.2/32 dev lo && exec $<TARGET_FILE:chronos_ntp_interop_tests> --gtest_filter=*ntpd_client*")
    set_tests_properties(ntp_interop_ntpd_client_netns PROPERTIES
        LABELS interop RUN_SERIAL TRUE TIMEOUT 120)
endif()
