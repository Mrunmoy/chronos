#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Local release *preparation* (Charon/Iris-style). Builds validation artifacts under
# ~/chronos-recovery (or --out). Does NOT tag, push, create GitHub Releases, or publish.
#
# Usage: tools/ci/prepare_release.sh [--out DIR] [--skip-tests]
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

if [[ -z ${CHRONOS_IN_NIX_SHELL:-} && -f $root/flake.nix ]] && command -v nix >/dev/null 2>&1; then
    export CHRONOS_IN_NIX_SHELL=1
    exec nix develop "$root" -c bash "$0" "$@"
fi

out=""
skip_tests=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --out) out=$2; shift 2 ;;
        --skip-tests) skip_tests=1; shift ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) echo "unknown: $1" >&2; exit 2 ;;
    esac
done

sha=$(git rev-parse HEAD)
short=$(git rev-parse --short=12 HEAD)
dirty=$(git status --porcelain | wc -l | tr -d ' ')
stamp=$(date -u +%Y%m%dT%H%M%SZ)
out=${out:-$HOME/chronos-recovery/release-prep-${short}-${stamp}}
mkdir -p "$out"

{
    echo "kind=release-prep"
    echo "commit=$sha"
    echo "short=$short"
    echo "dirty_paths=$dirty"
    echo "branch=$(git rev-parse --abbrev-ref HEAD)"
    echo "started_utc=$stamp"
    echo "publish=forbidden"
} | tee "$out/manifest.txt"

echo running >"$out/status"

# 1) Workflow draft sanity
tools/ci/verify_workflows.sh | tee "$out/verify_workflows.log"

# 2) Host unit + package consumer (optional skip)
if [[ $skip_tests -eq 0 ]]; then
    cmake --preset host-debug
    cmake --build --preset host-debug -j"$(nproc)"
    ctest --test-dir build/host-debug -L "unit|package" --output-on-failure \
        | tee "$out/ctest-host-debug-unit-package.log"
fi

# 3) Source archive + sha256
tools/ci/make_source_archive.sh "$out" HEAD | tee "$out/archive.log"

# 4) Snapshot design docs
mkdir -p "$out/docs-snapshot"
cp -a docs/CAPABILITIES.md docs/VALIDATION.md docs/TRACEABILITY.md docs/SECURITY.md \
    docs/CODING_STANDARD.md docs/PLATFORM_RUNTIME.md "$out/docs-snapshot/" 2>/dev/null || \
cp -a docs/CAPABILITIES.md docs/VALIDATION.md docs/TRACEABILITY.md docs/SECURITY.md \
    docs/CODING_STANDARD.md "$out/docs-snapshot/"

# 5) Install tree smoke (host-release) when tests enabled
if [[ $skip_tests -eq 0 ]]; then
    cmake --preset host-release
    cmake --build --preset host-release -j"$(nproc)"
    cmake --install build/host-release --prefix "$out/prefix"
    echo "install_prefix=$out/prefix" >>"$out/manifest.txt"
fi

{
    echo "ended_utc=$(date -u +%Y%m%dT%H%M%SZ)"
    echo "note=local artifacts only; owner must approve any publish"
} | tee -a "$out/manifest.txt" >"$out/summary.txt"

echo pass >"$out/status"
echo "prepare_release: PASS out=$out (not published)"
echo "$out" >"$HOME/chronos-recovery/release-prep-latest.path"
