# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Module, test and hardening helpers shared by every chronos component.

include_guard(GLOBAL)

function(chronos_apply_warnings target)
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
        -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Wnull-dereference
        $<$<BOOL:${CHRONOS_WERROR}>:-Werror>)
endfunction()

function(chronos_apply_sanitizers target)
    if(CMAKE_CROSSCOMPILING)
        return()
    endif()
    if(CHRONOS_ENABLE_SANITIZERS)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=all -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize=vptr)
    endif()
    if(CHRONOS_ENABLE_TSAN)
        target_compile_options(${target} PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=thread)
    endif()
    if(CHRONOS_ENABLE_COVERAGE)
        target_compile_options(${target} PRIVATE --coverage)
        target_link_options(${target} PRIVATE --coverage)
    endif()
endfunction()

# Library code: freestanding-friendly, no exceptions, no RTTI.
function(chronos_apply_library_flags target)
    target_compile_options(${target} PRIVATE -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections)
    chronos_apply_sanitizers(${target})
endfunction()

# chronos_add_module(<name> [INTERFACE] [HOST_ONLY] [HOSTED] [SOURCES ...] [PUBLIC_DEPS ...]
#                    [PRIVATE_DEPS ...])
# Creates chronos_<name> with alias chronos::<name>, headers under include/chronos/<name>/.
#   HOST_ONLY  not created on bare-metal (CMAKE_SYSTEM_NAME Generic) builds; callers test
#              if(TARGET chronos_<name>) before using it.
#   HOSTED     host-side infrastructure that may allocate and use the full standard library
#              (e.g. the simulator): no -fno-exceptions/-fno-rtti library flags and not
#              registered in CHRONOS_MODULE_TARGETS, so the symbol audit skips it. Still
#              installed and exported.
function(chronos_add_module name)
    cmake_parse_arguments(ARG "INTERFACE;HOST_ONLY;HOSTED" "" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS" ${ARGN})
    if(ARG_HOST_ONLY AND CMAKE_SYSTEM_NAME STREQUAL "Generic")
        return()
    endif()
    set(_target chronos_${name})
    set(_inc "${CMAKE_CURRENT_SOURCE_DIR}/include")
    if(ARG_INTERFACE OR NOT ARG_SOURCES)
        add_library(${_target} INTERFACE)
        target_include_directories(${_target} INTERFACE
            $<BUILD_INTERFACE:${_inc}> $<INSTALL_INTERFACE:include>)
        target_compile_features(${_target} INTERFACE cxx_std_20)
        if(ARG_PUBLIC_DEPS)
            target_link_libraries(${_target} INTERFACE ${ARG_PUBLIC_DEPS})
        endif()
    else()
        add_library(${_target} STATIC ${ARG_SOURCES})
        target_include_directories(${_target} PUBLIC
            $<BUILD_INTERFACE:${_inc}> $<INSTALL_INTERFACE:include>)
        target_compile_features(${_target} PUBLIC cxx_std_20)
        chronos_apply_warnings(${_target})
        if(ARG_HOSTED)
            chronos_apply_sanitizers(${_target})
        else()
            chronos_apply_library_flags(${_target})
        endif()
        if(ARG_PUBLIC_DEPS)
            target_link_libraries(${_target} PUBLIC ${ARG_PUBLIC_DEPS})
        endif()
        if(ARG_PRIVATE_DEPS)
            target_link_libraries(${_target} PRIVATE ${ARG_PRIVATE_DEPS})
        endif()
    endif()
    set_target_properties(${_target} PROPERTIES EXPORT_NAME ${name})
    add_library(chronos::${name} ALIAS ${_target})
    if(NOT ARG_HOSTED)
        set_property(GLOBAL APPEND PROPERTY CHRONOS_MODULE_TARGETS ${_target})
    endif()
    if(EXISTS "${_inc}")
        install(DIRECTORY "${_inc}/" DESTINATION include)
    endif()
    install(TARGETS ${_target} EXPORT chronos-targets ARCHIVE DESTINATION lib)
endfunction()

# chronos_add_test(<name> SOURCES ... DEPS ... [LABELS ...] [NO_UNIT_LABEL] [PROPERTIES ...]):
# host GoogleTest executable whose tests are registered with CTest. Every test gets LABELS plus
# "unit" unless NO_UNIT_LABEL is given (interop, stress and other tests outside the default unit
# set). PROPERTIES are extra single-valued CTest properties (e.g. RUN_SERIAL TRUE TIMEOUT 120).
function(chronos_add_test name)
    cmake_parse_arguments(ARG "NO_UNIT_LABEL" "" "SOURCES;DEPS;LABELS;PROPERTIES" ${ARGN})
    if(NOT CHRONOS_BUILD_TESTS)
        return()
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_DEPS} GTest::gtest GTest::gmock GTest::gtest_main)
    target_compile_features(${name} PRIVATE cxx_std_20)
    chronos_apply_warnings(${name})
    chronos_apply_sanitizers(${name})
    include(GoogleTest)
    set(_labels ${ARG_LABELS})
    if(NOT ARG_NO_UNIT_LABEL)
        list(APPEND _labels unit)
    endif()
    set(_props "")
    if(ARG_PROPERTIES)
        set(_props PROPERTIES ${ARG_PROPERTIES})
    endif()
    gtest_discover_tests(${name} DISCOVERY_TIMEOUT 120 DISCOVERY_MODE PRE_TEST ${_props})
    # LABELS is list-valued, which gtest_discover_tests(PROPERTIES) flattens (only the first
    # label would survive). Apply it from a CTest include that runs after discovery, using the
    # <target>_TESTS list the discovery script defines.
    if(_labels)
        set(_label_script "${CMAKE_CURRENT_BINARY_DIR}/${name}_labels.cmake")
        file(WRITE "${_label_script}"
            "if(${name}_TESTS)\n"
            "    set_tests_properties(\${${name}_TESTS} PROPERTIES LABELS \"${_labels}\")\n"
            "endif()\n")
        set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${_label_script}")
    endif()
endfunction()

# Add every immediate subdirectory of the current source dir that has a CMakeLists.txt, so
# independent components can be added without editing a shared list.
function(chronos_add_child_directories)
    file(GLOB _children LIST_DIRECTORIES true RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/*")
    list(SORT _children)
    foreach(_c IN LISTS _children)
        if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${_c}" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_c}/CMakeLists.txt"
           AND NOT _c STREQUAL "support")
            add_subdirectory(${_c})
        endif()
    endforeach()
endfunction()
