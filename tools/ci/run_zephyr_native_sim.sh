#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build and run the Chronos Zephyr native_sim smoke (examples/zephyr_native_sim).
#
# Requires: west, dtc, a Zephyr tree (ZEPHYR_BASE or CHRONOS_ZEPHYR_BASE), host toolchain.
# Example:
#   export ZEPHYR_BASE=/home/mrumoy/ncs/v3.2.4/zephyr
#   export ZEPHYR_TOOLCHAIN_VARIANT=host
#   tools/ci/run_zephyr_native_sim.sh

set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
build_dir=${CHRONOS_ZEPHYR_BUILD_DIR:-"$root/build/zephyr-native-sim"}
zephyr_base=${CHRONOS_ZEPHYR_BASE:-${ZEPHYR_BASE:-}}

if [[ -z $zephyr_base || ! -d $zephyr_base ]]; then
    echo "run_zephyr_native_sim: set ZEPHYR_BASE or CHRONOS_ZEPHYR_BASE to a Zephyr tree" >&2
    exit 2
fi
if ! command -v west >/dev/null; then
    echo "run_zephyr_native_sim: west not found" >&2
    exit 2
fi
if ! command -v dtc >/dev/null; then
    echo "run_zephyr_native_sim: dtc not found (nix develop provides it)" >&2
    exit 2
fi

export ZEPHYR_BASE=$zephyr_base
export ZEPHYR_TOOLCHAIN_VARIANT=${ZEPHYR_TOOLCHAIN_VARIANT:-host}

echo "ZEPHYR_BASE=$ZEPHYR_BASE"
echo "build_dir=$build_dir"

# Prefer the 64-bit native_sim target: host libstdc++ is LP64; 32-bit needs multilib C++.
board=${CHRONOS_ZEPHYR_BOARD:-native_sim/native/64}
west -z "$zephyr_base" build -b "$board" "$root/examples/zephyr_native_sim" -d "$build_dir" \
    --pristine -- -DEXTRA_ZEPHYR_MODULES="$root"

exe=$(find "$build_dir" -name zephyr.exe -type f | head -1)
if [[ -z $exe ]]; then
    echo "run_zephyr_native_sim: zephyr.exe not found under $build_dir" >&2
    exit 1
fi

# -stop_at bounds simulated time; app should print PASS and return before that.
out=$(mktemp)
trap 'rm -f "$out"' EXIT
set +e
"$exe" -no-rt -stop_at=2 >"$out" 2>&1
rc=$?
set -e
cat "$out"
if ! grep -q 'CHRONOS-ZEPHYR PASS' "$out"; then
    echo "run_zephyr_native_sim: PASS line missing (exit $rc)" >&2
    exit 1
fi
if grep -q 'FAIL' "$out"; then
    echo "run_zephyr_native_sim: FAIL line present" >&2
    exit 1
fi
echo "run_zephyr_native_sim: OK"
exit 0
