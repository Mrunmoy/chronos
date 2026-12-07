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

# chronos_add_module(<name> [INTERFACE] [SOURCES ...] [PUBLIC_DEPS ...] [PRIVATE_DEPS ...])
# Creates chronos_<name> with alias chronos::<name>, headers under include/chronos/<name>/.
function(chronos_add_module name)
    cmake_parse_arguments(ARG "INTERFACE" "" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS" ${ARGN})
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
        chronos_apply_library_flags(${_target})
        if(ARG_PUBLIC_DEPS)
            target_link_libraries(${_target} PUBLIC ${ARG_PUBLIC_DEPS})
        endif()
        if(ARG_PRIVATE_DEPS)
            target_link_libraries(${_target} PRIVATE ${ARG_PRIVATE_DEPS})
        endif()
    endif()
    set_target_properties(${_target} PROPERTIES EXPORT_NAME ${name})
    add_library(chronos::${name} ALIAS ${_target})
    set_property(GLOBAL APPEND PROPERTY CHRONOS_MODULE_TARGETS ${_target})
    if(EXISTS "${_inc}")
        install(DIRECTORY "${_inc}/" DESTINATION include)
    endif()
    install(TARGETS ${_target} EXPORT chronos-targets ARCHIVE DESTINATION lib)
endfunction()

# chronos_add_test(<name> SOURCES ... DEPS ...): host GoogleTest executable registered with CTest.
function(chronos_add_test name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;LABELS" ${ARGN})
    if(NOT CHRONOS_BUILD_TESTS)
        return()
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE ${ARG_DEPS} GTest::gtest GTest::gmock GTest::gtest_main)
    target_compile_features(${name} PRIVATE cxx_std_20)
    chronos_apply_warnings(${name})
    chronos_apply_sanitizers(${name})
    include(GoogleTest)
    gtest_discover_tests(${name} DISCOVERY_TIMEOUT 120 DISCOVERY_MODE PRE_TEST PROPERTIES LABELS "${ARG_LABELS};unit")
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
