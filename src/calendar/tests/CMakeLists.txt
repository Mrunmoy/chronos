# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_test(chronos_calendar_tests
    SOURCES test_civil.cpp test_instant.cpp test_leap_table.cpp test_leap_file.cpp test_rfc3339.cpp
            test_ixdtf_iso8601.cpp
    DEPS chronos::calendar
    LABELS calendar)
if(TARGET chronos_calendar_tests)
    target_include_directories(chronos_calendar_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vectors")
    target_compile_definitions(chronos_calendar_tests PRIVATE
        CHRONOS_CALENDAR_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
endif()

# The compiled-in leap table must be exactly what the generator produces from the checked-in
# source files (reproducible updates).
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME calendar_default_leap_table_reproducible
        COMMAND ${CMAKE_COMMAND}
            -DPYTHON=${Python3_EXECUTABLE}
            -DSCRIPT=${PROJECT_SOURCE_DIR}/tools/leapdata/gen_leap_table.py
            -DLIST=${CMAKE_CURRENT_SOURCE_DIR}/data/leap-seconds.list
            -DIERS=${CMAKE_CURRENT_SOURCE_DIR}/data/Leap_Second.dat
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/default_leap_table.regen.hpp
            -DEXPECTED=${PROJECT_SOURCE_DIR}/src/calendar/include/chronos/calendar/default_leap_table.hpp
            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_leap_table.cmake)
    set_tests_properties(calendar_default_leap_table_reproducible PROPERTIES LABELS "calendar;unit")
endif()
