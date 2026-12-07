# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Built only when Chronos is consumed as a Zephyr module (see zephyr/CMakeLists.txt) or when
# CHRONOS_ZEPHYR_BASE is set for an out-of-tree helper build. Host Chronos presets skip this
# directory: native_sim is the validation target (tools/ci/run_zephyr_native_sim.sh).

if(NOT DEFINED ZEPHYR_BASE AND NOT CHRONOS_ZEPHYR_BASE)
    return()
endif()

# When included from the Zephyr module cmake, sources are added there. This file exists so
# chronos_add_child_directories() finds a CMakeLists and so host trees document the layout.
message(STATUS "chronos zephyr adapter: sources provided via zephyr/module.yml")
