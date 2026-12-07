#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Build the libFuzzer harnesses (preset `fuzz`, Clang + ASan/UBSan) and run each for a fixed
# time. A smoke run catches regressions that seeds or a short search reach; it is not a fuzzing
# campaign. Seeds: fuzz/<module>/corpus_<name> or fuzz/<module>/corpus when present (copied, the
# committed corpus is never modified); dictionary: fuzz/<module>/<module>.dict when present.
# Crash inputs are written to build/fuzz/artifacts/.
#
# Usage: tools/ci/fuzz_smoke.sh [seconds-per-harness]   (default 60)
set -euo pipefail
cd "$(dirname "$0")/../.."

seconds=${1:-60}
jobs=${CHRONOS_JOBS:-2}
cmake --preset fuzz
cmake --build --preset fuzz -j"$jobs"

artifacts=build/fuzz/artifacts
mkdir -p "$artifacts"
status=0
for harness in $(find build/fuzz/fuzz -type f -perm -u+x -name 'chronos_fuzz_*' | sort); do
    name=$(basename "$harness")              # chronos_fuzz_<module>[_<part>]
    rest=${name#chronos_fuzz_}
    module=${rest%%_*}
    part=${rest#"$module"}; part=${part#_}
    work=$(mktemp -d)
    seeds=()
    [[ -n $part ]] && seeds+=("fuzz/$module/corpus_$part")
    seeds+=("fuzz/$module/corpus")
    for seed in "${seeds[@]}"; do
        if [[ -d $seed ]]; then
            cp -r "$seed"/. "$work"/
            break
        fi
    done
    dict=()
    [[ -f fuzz/$module/$module.dict ]] && dict=("-dict=fuzz/$module/$module.dict")
    echo "== $name: ${seconds}s, $(find "$work" -type f | wc -l) seeds"
    if ! "$harness" -max_total_time="$seconds" -print_final_stats=1 "${dict[@]}" \
            -artifact_prefix="$artifacts/${name}-" "$work" 2>&1 | tail -n 12; then
        echo "!! $name failed"
        status=1
    fi
    rm -rf "$work"
done
exit $status
