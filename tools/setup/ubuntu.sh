#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Development environment without Nix, for Debian/Ubuntu (tested on Ubuntu 24.04).
# Installs host compilers, sanitizer/fuzzer runtimes, ARM bare-metal and AArch64 cross
# toolchains, QEMU, coverage and NTP/PTP interoperability tools.
#
# Usage: sudo tools/setup/ubuntu.sh [--no-interop]
set -euo pipefail
interop=1
[[ "${1:-}" == "--no-interop" ]] && interop=0
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq \
    build-essential cmake ninja-build git python3 \
    clang lld llvm libclang-rt-18-dev \
    libgtest-dev libgmock-dev googletest gcovr \
    gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib picolibc-arm-none-eabi \
    gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
    qemu-system-arm qemu-user

if [[ $interop == 1 ]]; then
    # ntpsec and chrony packages conflict (both provide the system time daemon). Install ntpsec
    # and linuxptp normally, and unpack chrony's binaries under /opt/chrony; interop tests run
    # the daemons in the foreground on private ports and never manage the system clock.
    apt-get install -y -qq ntpsec linuxptp iproute2
    tmp=$(mktemp -d)
    (cd "$tmp" && apt-get download chrony >/dev/null && dpkg -x chrony_*.deb /opt/chrony)
    rm -rf "$tmp"
fi

"$(dirname "$0")/build-cross-gtest.sh" /opt/chronos/aarch64
echo "chronos development environment ready"
