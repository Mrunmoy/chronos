# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

chronos_add_module(core INTERFACE)
if(CHRONOS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
