#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Commit-pinned wall-clock *repeated-stress* soak: re-runs accelerated stress binaries until a
# real deadline. Distinct from continuous endurance (tools/ci/run_continuous_endurance.sh).
#
# Provenance:
#   * Builds into an isolated directory under --out (never silently reuses build/host-debug).
#   * Records source commit, dirty state, build config, and sha256 of every binary.
#   * Duration uses monotonic elapsed time (python time.monotonic).
#
# Usage:
#   tools/ci/run_wall_clock_soak.sh [--hours N] [--stress-scale S] [--out DIR]
#
# Results under --out (default ~/chronos-recovery/soak-repeated-<shortsha>-<stamp>/):
#   manifest.txt provenance.txt binaries.sha256 status iterations.log summary.txt
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

# Always re-exec under the Nix flake shell so isolated builds get a working toolchain.
if [[ -z ${CHRONOS_IN_NIX_SHELL:-} && -f $root/flake.nix ]] && command -v nix >/dev/null 2>&1; then
    export CHRONOS_IN_NIX_SHELL=1
    exec nix develop "$root" -c bash "$0" "$@"
fi

hours=${CHRONOS_SOAK_HOURS:-2}
scale=${CHRONOS_STRESS_SCALE:-1}
jobs=${CHRONOS_JOBS:-$(nproc 2>/dev/null || echo 2)}
out=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --hours) hours=$2; shift 2 ;;
        --stress-scale) scale=$2; shift 2 ;;
        --out) out=$2; shift 2 ;;
        --build-dir)
            echo "soak: --build-dir removed; builds are always isolated under --out/build" >&2
            exit 2
            ;;
        -h|--help)
            sed -n '2,24p' "$0"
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
out=${out:-${CHRONOS_SOAK_OUT:-$HOME/chronos-recovery/soak-repeated-${short}-${stamp}}}
mkdir -p "$out"
: >"$out/iterations.log"

bins_rel=(
    tests/stress/stress_discipline
    tests/stress/stress_timers
    tests/stress/stress_leap_seconds
    src/sim/tests/chronos_sim_stress_tests
)

build_dir="$out/build"
mkdir -p "$build_dir"

echo "soak: isolated configure+build commit=$short dirty=$dirty -> $build_dir" | tee -a "$out/iterations.log"
cmake -S "$root" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_C_COMPILER=gcc \
    -DCHRONOS_BUILD_TESTS=ON \
    -DCHRONOS_BUILD_EXAMPLES=OFF \
    -DCHRONOS_BUILD_BENCHMARKS=OFF
cmake --build "$build_dir" -j"$jobs" --target \
    stress_discipline stress_timers stress_leap_seconds chronos_sim_stress_tests

: >"$out/binaries.sha256"
bins=()
for rel in "${bins_rel[@]}"; do
    if [[ ! -x $build_dir/$rel ]]; then
        echo "soak: missing binary $build_dir/$rel" >&2
        exit 1
    fi
    sha256sum "$build_dir/$rel" >>"$out/binaries.sha256"
    bins+=("$build_dir/$rel")
done

{
    echo "commit=$sha"
    echo "short=$short"
    echo "dirty_paths=$dirty"
    echo "built_utc=$(date -u +%Y%m%dT%H%M%SZ)"
    echo "build_dir=$build_dir"
    echo "build_type=RelWithDebInfo"
    echo "compiler=g++"
    cat "$out/binaries.sha256"
} | tee "$out/provenance.txt" >"$build_dir/soak-binary-provenance.txt"

{
    echo "kind=repeated-stress-soak"
    echo "commit=$sha"
    echo "short=$short"
    echo "dirty_paths=$dirty"
    echo "branch=$(git rev-parse --abbrev-ref HEAD)"
    echo "started_utc=$stamp"
    echo "hours=$hours"
    echo "CHRONOS_STRESS_SCALE=$scale"
    echo "build_dir=$build_dir"
    echo "host=$(uname -n)"
    echo "duration_clock=monotonic"
    echo "cmdline=$0 --hours $hours --stress-scale $scale --out $out"
} >"$out/manifest.txt"

echo running >"$out/status"

read -r start_mono deadline_mono <<<"$(python3 -c "import time; s=time.monotonic(); print(f'{s} {s+float(\"$hours\")*3600}')")"

export CHRONOS_STRESS_SCALE="$scale"
echo "soak: commit $short repeated-stress ${hours}h scale=$scale out=$out" | tee -a "$out/iterations.log"

passes=0
fails=0
iters=0

while true; do
    if python3 -c "import time,sys; sys.exit(0 if time.monotonic() >= float('$deadline_mono') else 1)"; then
        break
    fi
    for bin in "${bins[@]}"; do
        if python3 -c "import time,sys; sys.exit(0 if time.monotonic() >= float('$deadline_mono') else 1)"; then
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
        remain=$(python3 -c "import time; print(max(0, int(float('$deadline_mono')-time.monotonic())))")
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
                echo "elapsed_monotonic_s=$(python3 -c "import time; print(time.monotonic()-float('$start_mono'))")"
            } >"$out/summary.txt"
            echo "soak: FAIL $name rc=$rc at $start (iter $iters)" | tee -a "$out/iterations.log"
            exit "$rc"
        fi
        echo "$start ${name} ${result} $((t1 - t0))s iter=$iters remain_s=$remain" \
            | tee -a "$out/iterations.log"
    done
done

{
    echo "ended_utc=$(date -u +%Y%m%dT%H%M%SZ)"
    echo "iterations=$iters"
    echo "passes=$passes"
    echo "fails=$fails"
    echo "elapsed_monotonic_s=$(python3 -c "import time; print(time.monotonic()-float('$start_mono'))")"
} >"$out/summary.txt"
echo pass >"$out/status"
echo "soak: PASS iterations=$iters passes=$passes out=$out" | tee -a "$out/iterations.log"
