#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Fetch the RTOS kernels the FreeRTOS and ThreadX adapter tests build against (their POSIX/Linux
# simulation ports), at pinned commits, and print the environment the `integration` preset reads.
#
# Usage: eval "$(tools/ci/fetch_rtos_sources.sh <dest-dir>)"
set -euo pipefail

dest=${1:?usage: fetch_rtos_sources.sh <dest-dir>}
mkdir -p "$dest"

fetch() { # <dir> <url> <commit>
    local dir=$dest/$1
    if [[ ! -d $dir/.git ]]; then
        git init -q "$dir"
        git -C "$dir" remote add origin "$2"
    fi
    git -C "$dir" fetch -q --depth 1 origin "$3"
    git -C "$dir" checkout -q --detach FETCH_HEAD
}

# FreeRTOS-Kernel main (V11.x) and Eclipse ThreadX master as validated on 2026-12-07.
fetch FreeRTOS-Kernel https://github.com/FreeRTOS/FreeRTOS-Kernel c47de1b5fa835d94dca33d393ff0cd9a24fa4945 >&2
fetch threadx https://github.com/eclipse-threadx/threadx b2868c3d2849aab95d04cedcf8885d3f81798c86 >&2

echo "export CHRONOS_FREERTOS_KERNEL_DIR=$(cd "$dest/FreeRTOS-Kernel" && pwd)"
echo "export CHRONOS_THREADX_DIR=$(cd "$dest/threadx" && pwd)"
