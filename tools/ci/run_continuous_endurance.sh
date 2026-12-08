#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Commit-pinned wall-clock *continuous* endurance campaign (one process, one timekeeper /
# timer queue / discipline state for the whole run). Distinct from the repeated-stress soak
# (tools/ci/run_wall_clock_soak.sh).
#
# Always builds into an isolated directory under --out; records binary sha256 + source commit.
# Duration uses monotonic elapsed time via the harness (std::chrono::steady_clock).
#
# Usage:
#   tools/ci/run_continuous_endurance.sh [--hours N] [--seconds S] [--out DIR] [--seed N]
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

# Always re-exec under the Nix flake shell so isolated builds get a working toolchain.
if [[ -z ${CHRONOS_IN_NIX_SHELL:-} && -f $root/flake.nix ]] && command -v nix >/dev/null 2>&1; then
    export CHRONOS_IN_NIX_SHELL=1
    exec nix develop "$root" -c bash "$0" "$@"
fi

hours=""
seconds=${CHRONOS_ENDURANCE_SECONDS:-}
seed=${CHRONOS_ENDURANCE_SEED:-1}
jobs=${CHRONOS_JOBS:-$(nproc 2>/dev/null || echo 2)}
out=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --hours) hours=$2; shift 2 ;;
        --seconds) seconds=$2; shift 2 ;;
        --seed) seed=$2; shift 2 ;;
        --out) out=$2; shift 2 ;;
        -h|--help)
            sed -n '2,20p' "$0"
            exit 0
            ;;
        *)
            echo "unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

if [[ -n $hours ]]; then
    seconds=$(python3 -c "print(int(float('$hours')*3600))")
fi
seconds=${seconds:-28800}

sha=$(git rev-parse HEAD)
short=$(git rev-parse --short=12 HEAD)
dirty=$(git status --porcelain | wc -l | tr -d ' ')
stamp=$(date -u +%Y%m%dT%H%M%SZ)
out=${out:-${CHRONOS_ENDURANCE_OUT:-$HOME/chronos-recovery/endurance-continuous-${short}-${stamp}}}
mkdir -p "$out"
build_dir="$out/build"
mkdir -p "$build_dir"

echo "endurance: isolated build commit=$short dirty=$dirty -> $build_dir" | tee "$out/launcher.log"
cmake -S "$root" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_C_COMPILER=gcc \
    -DCHRONOS_BUILD_TESTS=ON \
    -DCHRONOS_BUILD_EXAMPLES=OFF \
    -DCHRONOS_BUILD_BENCHMARKS=OFF
cmake --build "$build_dir" -j"$jobs" --target continuous_endurance

bin="$build_dir/tests/stress/continuous_endurance"
if [[ ! -x $bin ]]; then
    # Ninja may place it at build_dir root depending on target path
    bin=$(find "$build_dir" -type f -name continuous_endurance -perm -111 | head -n1)
fi
if [[ ! -x $bin ]]; then
    echo "endurance: continuous_endurance binary not found under $build_dir" >&2
    exit 1
fi

sha256sum "$bin" | tee "$out/binaries.sha256"
{
    echo "kind=continuous-endurance"
    echo "commit=$sha"
    echo "short=$short"
    echo "dirty_paths=$dirty"
    echo "branch=$(git rev-parse --abbrev-ref HEAD)"
    echo "started_utc=$stamp"
    echo "seconds=$seconds"
    echo "seed=$seed"
    echo "build_dir=$build_dir"
    echo "binary=$bin"
    echo "host=$(uname -n)"
    echo "duration_clock=steady_clock"
    cat "$out/binaries.sha256"
} | tee "$out/manifest.txt" >"$out/provenance.txt"

echo running >"$out/status"
echo "$out" >"$HOME/chronos-recovery/endurance-latest.path"

export CHRONOS_ENDURANCE_SECONDS="$seconds"
export CHRONOS_ENDURANCE_SEED="$seed"

set +e
"$bin" >"$out/continuous_endurance.stdout" 2>"$out/continuous_endurance.stderr"
rc=$?
set -e

{
    echo "ended_utc=$(date -u +%Y%m%dT%H%M%SZ)"
    echo "exit_rc=$rc"
    tail -n 5 "$out/continuous_endurance.stdout" 2>/dev/null || true
} >"$out/summary.txt"

if [[ $rc -eq 0 ]]; then
    echo pass >"$out/status"
else
    echo fail >"$out/status"
fi
echo "endurance: finished rc=$rc out=$out" | tee -a "$out/launcher.log"
exit "$rc"
