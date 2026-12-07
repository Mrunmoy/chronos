#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Commit-pinned wall-clock endurance soak over the existing accelerated stress binaries.
# Distinct from `ctest --preset stress` (simulated time only): this keeps the process
# alive for real wall-clock hours, re-running stress_* / sim_long_run until the deadline.
#
# Usage (from anywhere):
#   tools/ci/run_wall_clock_soak.sh [--hours N] [--stress-scale S] [--build-dir DIR] [--out DIR]
#
# Environment overrides: CHRONOS_SOAK_HOURS (default 2), CHRONOS_STRESS_SCALE (default 1),
# CHRONOS_JOBS, CHRONOS_SOAK_OUT.
#
# Results live under --out (default ~/chronos-recovery/soak-<shortsha>-<stamp>/):
#   manifest.txt   commit, config, start/end
#   status         running | pass | fail
#   iterations.log one line per binary run
#   summary.txt    final tallies
#
# Check progress without attaching:
#   cat "$OUT/status"; tail -n 20 "$OUT/iterations.log"
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

hours=${CHRONOS_SOAK_HOURS:-2}
scale=${CHRONOS_STRESS_SCALE:-1}
jobs=${CHRONOS_JOBS:-2}
build_dir=""
out=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --hours) hours=$2; shift 2 ;;
        --stress-scale) scale=$2; shift 2 ;;
        --build-dir) build_dir=$2; shift 2 ;;
        --out) out=$2; shift 2 ;;
        -h|--help)
            sed -n '2,30p' "$0"
            exit 0
            ;;
        *)
            echo "unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

if ! [[ "$hours" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
    echo "hours must be a number, got: $hours" >&2
    exit 2
fi

sha=$(git rev-parse HEAD)
short=$(git rev-parse --short=12 HEAD)
dirty=$(git status --porcelain | wc -l | tr -d ' ')
stamp=$(date -u +%Y%m%dT%H%M%SZ)
out=${out:-${CHRONOS_SOAK_OUT:-$HOME/chronos-recovery/soak-${short}-${stamp}}}
mkdir -p "$out"

if [[ -z "$build_dir" ]]; then
    if [[ -x build/stress/tests/stress/stress_discipline ]]; then
        build_dir=build/stress
    elif [[ -x build/host-debug/tests/stress/stress_discipline ]]; then
        build_dir=build/host-debug
    else
        build_dir=build/stress
    fi
fi

ensure_binaries()
{
    local need=0
    local b
    for b in tests/stress/stress_discipline tests/stress/stress_timers \
             tests/stress/stress_leap_seconds src/sim/tests/chronos_sim_stress_tests; do
        if [[ ! -x "$build_dir/$b" ]]; then
            need=1
            break
        fi
    done
    if [[ $need -eq 0 ]]; then
        return 0
    fi
    echo "soak: configuring and building stress preset into $build_dir" | tee -a "$out/iterations.log"
    cmake --preset stress
    cmake --build --preset stress -j"$jobs"
    build_dir=build/stress
}

ensure_binaries

bins=(
    "$build_dir/tests/stress/stress_discipline"
    "$build_dir/tests/stress/stress_timers"
    "$build_dir/tests/stress/stress_leap_seconds"
    "$build_dir/src/sim/tests/chronos_sim_stress_tests"
)

{
    echo "commit=$sha"
    echo "short=$short"
    echo "dirty_paths=$dirty"
    echo "branch=$(git rev-parse --abbrev-ref HEAD)"
    echo "started_utc=$stamp"
    echo "hours=$hours"
    echo "CHRONOS_STRESS_SCALE=$scale"
    echo "build_dir=$build_dir"
    echo "host=$(uname -n)"
    echo "cmdline=$0 --hours $hours --stress-scale $scale --build-dir $build_dir --out $out"
} >"$out/manifest.txt"

echo running >"$out/status"
: >"$out/iterations.log"

deadline_epoch=$(python3 -c "import time; print(int(time.time() + float('$hours') * 3600))")
passes=0
fails=0
iters=0

export CHRONOS_STRESS_SCALE="$scale"

echo "soak: commit $short wall-clock ${hours}h scale=$scale out=$out" | tee -a "$out/iterations.log"

while true; do
    now=$(date +%s)
    if (( now >= deadline_epoch )); then
        break
    fi
    for bin in "${bins[@]}"; do
        now=$(date +%s)
        if (( now >= deadline_epoch )); then
            break 2
        fi
        name=$(basename "$bin")
        start=$(date -u +%Y-%m-%dT%H:%M:%SZ)
        t0=$(date +%s)
        set +e
        "$bin" >"$out/${name}.last.stdout" 2>"$out/${name}.last.stderr"
        rc=$?
        set -e
        t1=$(date +%s)
        iters=$((iters + 1))
        if [[ $rc -eq 0 ]]; then
            passes=$((passes + 1))
            result=PASS
        else
            fails=$((fails + 1))
            result=FAIL
            cp -f "$out/${name}.last.stdout" "$out/${name}.fail-${iters}.stdout" 2>/dev/null || true
            cp -f "$out/${name}.last.stderr" "$out/${name}.fail-${iters}.stderr" 2>/dev/null || true
            echo fail >"$out/status"
            {
                echo "ended_utc=$(date -u +%Y%m%dT%H%M%SZ)"
                echo "iterations=$iters"
                echo "passes=$passes"
                echo "fails=$fails"
                echo "first_fail_binary=$name"
                echo "first_fail_rc=$rc"
            } >"$out/summary.txt"
            echo "soak: FAIL $name rc=$rc at $start (iter $iters)" | tee -a "$out/iterations.log"
            exit "$rc"
        fi
        echo "$start ${name} ${result} $((t1 - t0))s iter=$iters remain_s=$((deadline_epoch - t1))" \
            | tee -a "$out/iterations.log"
    done
done

{
    echo "ended_utc=$(date -u +%Y%m%dT%H%M%SZ)"
    echo "iterations=$iters"
    echo "passes=$passes"
    echo "fails=$fails"
} >"$out/summary.txt"
echo pass >"$out/status"
echo "soak: PASS iterations=$iters passes=$passes out=$out" | tee -a "$out/iterations.log"
