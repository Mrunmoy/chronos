# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
{
  description = "chronos: portable embedded timekeeping and clock synchronisation";

  # Inputs are fetched with git rather than GitHub archive tarballs so the shell also builds in
  # environments whose proxies allow git but not codeload/archive downloads.
  inputs = {
    nixpkgs.url = "git+https://github.com/NixOS/nixpkgs?ref=nixos-24.05&shallow=1";
    systems.url = "git+https://github.com/nix-systems/default?shallow=1";
    flake-utils = {
      url = "git+https://github.com/numtide/flake-utils?shallow=1";
      inputs.systems.follows = "systems";
    };
  };

  outputs = { self, nixpkgs, flake-utils, ... }:
    flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = import nixpkgs { inherit system; };
      in
      {
        devShells = {
          # Host C++20 (GCC + Clang), sanitizers, fuzzing, ARM/AArch64 cross, QEMU, NTP/PTP interop.
          default = pkgs.mkShell {
            name = "chronos";
            packages = with pkgs; [
              gcc-arm-embedded
              pkgsCross.aarch64-multiplatform.buildPackages.gcc
              qemu
              cmake
              ninja
              clang
              clang-tools
              llvmPackages.libllvm
              gtest
              gcovr
              gdb
              python3
              python3Packages.pyelftools
              dtc
              git
              chrony
              ntp
              linuxptp
            ];
            shellHook = ''
              export PS1="[chronos] \w $ "
            '';
          };

          # AArch64 Linux cross build of the host test suite, executed under qemu-aarch64.
          aarch64 = pkgs.mkShell {
            name = "chronos-aarch64";
            packages = [
              pkgs.pkgsCross.aarch64-multiplatform.buildPackages.gcc
              pkgs.qemu
              pkgs.cmake
              pkgs.ninja
            ];
            CHRONOS_AARCH64_GTEST = "${pkgs.pkgsCross.aarch64-multiplatform.gtest}";
            CHRONOS_AARCH64_GTEST_DEV = "${pkgs.pkgsCross.aarch64-multiplatform.gtest.dev}";
            CHRONOS_AARCH64_SYSROOT = "${pkgs.pkgsCross.aarch64-multiplatform.stdenv.cc.libc}";
          };

          # Slim shell used by CI for cross-compilation, QEMU acceptance and footprint checks.
          arm = pkgs.mkShell {
            name = "chronos-arm";
            packages = with pkgs; [
              gcc-arm-embedded
              pkgsCross.aarch64-multiplatform.buildPackages.gcc
              qemu
              cmake
              ninja
              python3
            ];
          };
        };
      }
    );
}
