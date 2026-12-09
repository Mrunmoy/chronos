#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Qualify the freestanding core: configure preset freestanding-core, build library archives,
# and audit linked undefined symbols for unwanted hosted libc++ / iostream / allocator deps.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

if [[ -z ${CHRONOS_IN_NIX_SHELL:-} && -f $root/flake.nix ]] && command -v nix >/dev/null 2>&1; then
    export CHRONOS_IN_NIX_SHELL=1
    exec nix develop "$root" -c bash "$0" "$@"
fi

out=${1:-$HOME/chronos-recovery/freestanding-core-$(git rev-parse --short=12 HEAD)}
mkdir -p "$out"
build=$out/build

# CI may export CMAKE_*_COMPILER_LAUNCHER=ccache for the matrix jobs. This script
# must still configure when ccache is not installed (freestanding job historically
# did not apt-install it).
if ! command -v ccache >/dev/null 2>&1; then
    unset CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER || true
fi

echo "freestanding: configure -> $build"
cmake --preset freestanding-core -B "$build"
cmake --build "$build" -j"$(nproc)"

{
    echo "commit=$(git rev-parse HEAD)"
    echo "short=$(git rev-parse --short=12 HEAD)"
    echo "dirty_paths=$(git status --porcelain | wc -l | tr -d ' ')"
    echo "preset=freestanding-core"
    echo "CHRONOS_FREESTANDING=ON"
} | tee "$out/manifest.txt"

# Collect .a from core modules and nm for forbidden patterns.
mapfile -t archives < <(find "$build" -name 'libchronos_*.a' | sort)
: >"$out/nm-defined.txt"
: >"$out/nm-undefined.txt"
for a in "${archives[@]}"; do
    echo "## $a" >>"$out/nm-defined.txt"
    nm -C "$a" 2>/dev/null | awk '$2 ~ /[TDBR]/ {print}' >>"$out/nm-defined.txt" || true
    echo "## $a" >>"$out/nm-undefined.txt"
    nm -C "$a" 2>/dev/null | awk '$1 == "U" {print}' >>"$out/nm-undefined.txt" || true
done

# Fail on obvious hosted/runtime deps that freestanding core must not need.
if rg -n 'std::(iostream|string|vector|function|allocator)|__cxa_throw|operator new' "$out/nm-undefined.txt" "$out/nm-defined.txt"; then
    echo "freestanding: forbidden symbols present" >&2
    echo fail >"$out/status"
    exit 1
fi

# Confirm chrono was not pulled via object filenames / strings in archives.
if rg -n 'bits/requires_hosted|basic_ostream' "$out/nm-undefined.txt"; then
    echo "freestanding: hosted chrono/iostream residue" >&2
    echo fail >"$out/status"
    exit 1
fi

echo pass >"$out/status"
echo "freestanding: PASS archives=${#archives[@]} out=$out"
ls -la "${archives[@]}" | tee "$out/archives.txt"
