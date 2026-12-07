#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Configure, build and test one CMake preset exactly as CI does. Run from any directory.
#
# Usage: tools/ci/run_preset.sh <preset>
# Environment: CHRONOS_JOBS (default 2) build and test parallelism. When GITHUB_STEP_SUMMARY is
# set, coverage and size reports are appended to it.
#
#   host/sanitizer/coverage/aarch64-linux/stress   configure, build, ctest --preset
#   arm-cortex-*                                   configure, build (archives are audited at
#                                                  build time), module size report
#   arm-qemu-mps2                                  configure, build, ctest (firmware under QEMU),
#                                                  size report including linked images
#   integration                                    as host presets, tests serially (needs root,
#                                                  daemons and tools/ci/fetch_rtos_sources.sh)
set -euo pipefail
cd "$(dirname "$0")/../.."

preset=${1:?usage: run_preset.sh <preset>}
jobs=${CHRONOS_JOBS:-2}
summary=${GITHUB_STEP_SUMMARY:-/dev/null}

cmake --preset "$preset"
cmake --build --preset "$preset" -j"$jobs"

case "$preset" in
    arm-cortex-*)
        python3 tools/ci/size_report.py "build/$preset" | tee -a "$summary"
        ;;
    arm-qemu-mps2)
        ctest --preset "$preset" -j"$jobs"
        python3 tools/ci/size_report.py "build/$preset" | tee -a "$summary"
        ;;
    integration)
        # Serial: the PTP interop tests share fixed veth/namespace names.
        ctest --preset "$preset" -j1
        ;;
    coverage)
        ctest --preset "$preset" -j"$jobs"
        mkdir -p build/coverage/report
        gcovr -r . build/coverage --filter 'src/' --exclude '.*/tests/.*' \
            --txt build/coverage/report/coverage.txt \
            --xml build/coverage/report/coverage.xml \
            --html-details build/coverage/report/index.html
        {
            echo "## Line coverage (library sources under src/, tests excluded)"
            echo '```'
            tail -n 4 build/coverage/report/coverage.txt
            echo '```'
        } | tee -a "$summary"
        ;;
    *)
        ctest --preset "$preset" -j"$jobs"
        ;;
esac
