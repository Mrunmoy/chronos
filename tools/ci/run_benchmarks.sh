#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Build the host benchmarks (preset `bench`) and print one markdown report with every
# benchmark's output, headed by the commit, compiler and host it ran on.
#
# Usage: tools/ci/run_benchmarks.sh [--quick] [--no-build]
#   --quick     fewer, shorter batches (smoke run; figures are noisier)
#   --no-build  use an existing build/bench
set -euo pipefail
cd "$(dirname "$0")/../.."

quick=""
build=1
for arg in "$@"; do
    case "$arg" in
        --quick) quick="--quick" ;;
        --no-build) build=0 ;;
        *) echo "unknown argument: $arg" >&2; exit 2 ;;
    esac
done

if [[ $build == 1 ]]; then
    cmake --preset bench >/dev/null
    cmake --build --preset bench -j"${CHRONOS_JOBS:-2}" >/dev/null
fi

dir=build/bench
echo "# Chronos host benchmarks"
echo
echo "- Commit: $(git rev-parse --short HEAD 2>/dev/null || echo unknown)$(git diff --quiet 2>/dev/null || echo ' (dirty)')"
echo "- Host: $(uname -srm); $(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2- | sed 's/^ //' || echo 'cpu unknown')"
echo "- Build: preset bench (Release, $(grep -m1 CMAKE_CXX_COMPILER: "$dir/CMakeCache.txt" | cut -d= -f2))"
echo
echo "Host figures characterise algorithms and catch regressions; they are not latency"
echo "guarantees for any target. Method: see bench/bench_harness.hpp."
echo

for b in "$dir"/bench/chronos_bench_clock "$dir"/bench/chronos_bench_timer_ops "$dir"/bench/chronos_bench_codecs; do
    [[ -x $b ]] && "$b" $quick && echo
done

# Module-owned benchmarks with their own output format.
if [[ -x $dir/src/timers/chronos_bench_timers ]]; then
    echo "## Timer index comparison (src/timers/bench)"
    echo
    echo '```'
    if [[ -n $quick ]]; then
        echo "(skipped in --quick mode)"
    else
        "$dir"/src/timers/chronos_bench_timers
    fi
    echo '```'
    echo
fi
if [[ -x $dir/src/timekeeping/chronos_bench_timekeeper ]]; then
    echo "## Timekeeper with host counter (src/timekeeping/bench)"
    echo
    echo '```'
    "$dir"/src/timekeeping/chronos_bench_timekeeper
    echo '```'
fi
