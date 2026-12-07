# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

foreach(_m IN LISTS CHRONOS_ALL_MODULES)
    string(TOUPPER ${_m} _M)
    if(CHRONOS_WITH_${_M} AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_m}/CMakeLists.txt")
        add_subdirectory(${_m})
    endif()
endforeach()
