#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Cross-build GoogleTest for AArch64 Linux from the distribution's googletest sources
# (/usr/src/googletest) into a prefix used by cmake/toolchains/aarch64-linux-gnu.cmake.
set -euo pipefail
prefix=${1:-/opt/chronos/aarch64}
src=${GTEST_SRC:-/usr/src/googletest}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cmake -S "$src" -B "$work" -G Ninja \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" >/dev/null
cmake --build "$work" >/dev/null
cmake --install "$work" >/dev/null
echo "GoogleTest for aarch64 installed in $prefix"
