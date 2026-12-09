#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Convenience build, test, format, and verification runner for Chronos
# (Charon / Iris / Hephaestus conventions).

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

usage() {
    cat <<'EOF'
Usage: ./tools/build.sh [command]

Commands:
  all (default)   host-debug, sanitizers (ASan+UBSan), tsan, host-release package smoke
  debug           Configure, build, and test host-debug preset
  sanitizers      Configure, build, and test asan preset (ASan + UBSan)
  tsan            Configure, build, and test tsan preset (ThreadSanitizer)
  clang           Configure, build, and test clang-debug preset
  release         Configure, build, and test host-release (incl. package consumer)
  examples        Build host-debug and run ctest -L example
  freestanding    Qualify freestanding-core (tools/ci/check_freestanding.sh)
  aarch64         Configure, build, and test aarch64-linux under qemu-user
  arm             Cross-build arm-qemu-mps2 and run QEMU example tests
  format          Verify clang-format and static hygiene (no relative includes)
  format-fix      Format project C++ sources in place with clang-format
  clean           Remove build/ and dist/
  -h, --help      Show this help message

Set CHRONOS_JOBS to cap build parallelism (default: nproc).
Nix is used only when required tools are missing from PATH.
EOF
}

jobs() {
    echo "${CHRONOS_JOBS:-$(nproc 2>/dev/null || echo 4)}"
}

have_host_tools() {
    command -v cmake >/dev/null 2>&1 && command -v g++ >/dev/null 2>&1 && command -v ninja >/dev/null 2>&1
}

run_with_tools() {
    local probe="$1"
    local script="$2"
    if [[ -n ${IN_NIX_SHELL:-} || -n ${CHRONOS_IN_NIX_SHELL:-} ]] || "${probe}"; then
        bash -euo pipefail -c "${script}"
    elif command -v nix >/dev/null 2>&1 && [[ -f ${ROOT_DIR}/flake.nix ]]; then
        nix develop "${ROOT_DIR}" --command bash -euo pipefail -c "${script}"
    else
        bash -euo pipefail -c "${script}"
    fi
}

run_host() {
    run_with_tools have_host_tools "$1"
}

run_format() {
    if command -v clang-format >/dev/null 2>&1; then
        bash -euo pipefail -c "$1"
    elif command -v nix >/dev/null 2>&1 && [[ -f ${ROOT_DIR}/flake.nix ]]; then
        nix develop "${ROOT_DIR}" --command bash -euo pipefail -c "$1"
    else
        echo "Error: clang-format was not found." >&2
        exit 1
    fi
}

collect_cpp_files() {
    local dirs=(src)
    for d in examples tests fuzz bench; do
        [[ -d $d ]] && dirs+=("$d")
    done
    find "${dirs[@]}" -type f \( -name '*.hpp' -o -name '*.h' -o -name '*.cpp' -o -name '*.c' \) | sort
}

cmd_format() {
    echo "=== [build] Checking clang-format and static hygiene ==="
    run_format 'collect_cpp_files() {
        local dirs=(src)
        for d in examples tests fuzz bench; do [[ -d $d ]] && dirs+=("$d"); done
        find "${dirs[@]}" -type f \( -name "*.hpp" -o -name "*.h" -o -name "*.cpp" -o -name "*.c" \) | sort
    }
    mapfile -t files < <(collect_cpp_files)
    if [[ ${#files[@]} -gt 0 ]]; then
        clang-format --dry-run --Werror "${files[@]}"
    fi'
    local dirs=(src/)
    for d in examples tests fuzz bench; do
        [[ -d $d ]] && dirs+=("${d}/")
    done
    if grep -rn '#include.*\.\.' "${dirs[@]}" 2>/dev/null; then
        echo "Error: relative #include detected." >&2
        exit 1
    fi
    echo "[build] Static hygiene passed."
}

cmd_format_fix() {
    echo "=== [build] Formatting C++ sources in place ==="
    run_format 'collect_cpp_files() {
        local dirs=(src)
        for d in examples tests fuzz bench; do [[ -d $d ]] && dirs+=("$d"); done
        find "${dirs[@]}" -type f \( -name "*.hpp" -o -name "*.h" -o -name "*.cpp" -o -name "*.c" \) | sort
    }
    mapfile -t files < <(collect_cpp_files)
    if [[ ${#files[@]} -gt 0 ]]; then
        clang-format -i "${files[@]}"
    fi'
    echo "[build] Formatting complete."
}

cmd_debug() {
    echo "=== [build] host-debug ==="
    local j
    j="$(jobs)"
    run_host "cmake --preset host-debug && cmake --build --preset host-debug -j${j} && ctest --preset host-debug --output-on-failure -j${j}"
}

cmd_sanitizers() {
    echo "=== [build] asan (ASan + UBSan) ==="
    local j
    j="$(jobs)"
    run_host "cmake --preset asan && cmake --build --preset asan -j${j} && ctest --preset asan -L unit --output-on-failure -j${j}"
}

cmd_tsan() {
    echo "=== [build] tsan (ThreadSanitizer) ==="
    local j
    j="$(jobs)"
    run_host "cmake --preset tsan && cmake --build --preset tsan -j${j} && ctest --preset tsan -L unit --output-on-failure -j${j}"
}

cmd_clang() {
    echo "=== [build] clang-debug ==="
    local j
    j="$(jobs)"
    run_host "cmake --preset clang-debug && cmake --build --preset clang-debug -j${j} && ctest --preset clang-debug -L unit --output-on-failure -j${j}"
}

cmd_release() {
    echo "=== [build] host-release (+ package consumer) ==="
    local j
    j="$(jobs)"
    run_host "cmake --preset host-release && cmake --build --preset host-release -j${j} && ctest --test-dir build/host-release -L 'unit|package' --output-on-failure -j${j}"
}

cmd_examples() {
    echo "=== [build] host examples ==="
    local j
    j="$(jobs)"
    run_host "cmake --preset host-debug && cmake --build --preset host-debug -j${j} && ctest --test-dir build/host-debug -L example --output-on-failure -j${j}"
}

cmd_freestanding() {
    echo "=== [build] freestanding-core ==="
    run_host "tools/ci/check_freestanding.sh"
}

cmd_aarch64() {
    echo "=== [build] aarch64-linux ==="
    run_host "tools/ci/run_preset.sh aarch64-linux"
}

cmd_arm() {
    echo "=== [build] arm-qemu-mps2 ==="
    run_host "tools/ci/run_preset.sh arm-qemu-mps2"
}

cmd_clean() {
    echo "=== [build] Cleaning build/ and dist/ ==="
    rm -rf build dist
}

CMD="${1:-all}"
case "${CMD}" in
    all|ci)
        cmd_debug
        cmd_sanitizers
        cmd_tsan
        cmd_release
        ;;
    debug) cmd_debug ;;
    sanitizers|asan|ubsan) cmd_sanitizers ;;
    tsan) cmd_tsan ;;
    clang) cmd_clang ;;
    release) cmd_release ;;
    examples) cmd_examples ;;
    freestanding) cmd_freestanding ;;
    aarch64) cmd_aarch64 ;;
    arm) cmd_arm ;;
    format) cmd_format ;;
    format-fix) cmd_format_fix ;;
    clean) cmd_clean ;;
    -h|--help) usage ;;
    *)
        echo "Unknown command: ${CMD}" >&2
        usage >&2
        exit 1
        ;;
esac
