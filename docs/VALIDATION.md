# Validation

How each class of validation is executed, with the commands that exist in the repository today.
Classes marked **planned** have no harness yet; their requirement is in `docs/REQUIREMENTS.md`.

Every result quoted in a report names the commit, preset/configuration, toolchain version and
host. Raw outputs of long runs go to `results/raw/` (gitignored); summaries cite them.

## Host builds and unit tests

| Class | Command | Notes |
|---|---|---|
| GCC debug | `cmake --preset host-debug && cmake --build --preset host-debug -j2 && ctest --preset host-debug` | Default gate; includes package and audit tests. |
| GCC release | `cmake --preset host-release && cmake --build build/host-release -j2 && ctest --test-dir build/host-release` | Optimised build (no build/test preset defined). |
| Clang debug | `cmake --preset clang-debug && cmake --build --preset clang-debug -j2 && ctest --preset clang-debug` | |
| Clang release | `cmake --preset clang-release && cmake --build build/clang-release -j2 && ctest --test-dir build/clang-release` | |
| Portable 128-bit path | runs inside every host suite as `chronos_core_portable_u128_tests` (`CHRONOS_PORTABLE_U128`) | Same arithmetic tests without `__int128`. |

Warnings are errors (`CHRONOS_WERROR=ON`) with `-Wall -Wextra -Wpedantic -Wconversion
-Wsign-conversion -Wshadow -Wold-style-cast` and more (`cmake/chronos.cmake`). Library targets
build with `-fno-exceptions -fno-rtti`.

Test rules (all classes): GoogleTest; no real sleeps, time is injected
(`tests/support/include/chronos/test/manual_counter.hpp`); every defect fix has a regression
test.

## Sanitizers

| Class | Command | Scope |
|---|---|---|
| ASan + UBSan | `cmake --preset asan && cmake --build --preset asan -j2 && ctest --preset asan` | All unit tests; `-fno-sanitize-recover=all`, so any report fails the test. |
| TSan | `cmake --preset tsan && cmake --build --preset tsan -j2 && ctest --preset tsan` | All unit tests; the concurrency stress tests (`seqlock.concurrent_readers_*`, `timekeeper_concurrency.*`) are the targets. |

Sanitizer builds skip the package-consumer tests (instrumented archives cannot link into the
plain consumer).

## Independent numerical references

Arithmetic is checked against exact rational results computed by Python integers/`Fraction`,
which share no code or precision limit with the C++ implementation:

```
python3 tools/refgen/arith_vectors.py > tests/vectors/arith_vectors.inc   # regenerate
git diff --exit-code tests/vectors/                                        # must be unchanged
```

New numerical modules add their own generator under `tools/refgen/` with a distinct file name
and commit the generated vectors.

## Allocation, exception and RTTI audit

`ctest -L audit` (part of every host preset) runs `tools/audit/check_symbols.py` over every
compiled module archive plus a probe object that includes every public header of the enabled
modules and the explicit instantiations in `tests/symbol_audit/template_instantiations.inc`.
It fails on undefined references to heap functions, `operator new/delete`, exception runtime,
`__dynamic_cast`, typeinfo, static-destructor registration, and on emitted RTTI. Modules that
add public templates extend the instantiation list.

## Package consumer

`ctest -L package` installs the build into a scratch prefix and builds and runs
`tools/package_consumer` with `find_package(chronos REQUIRED)`.

## Deployment profiles

`cmake --preset profile-<minimal|standalone|networked|precision> && cmake --build
build/profile-<name> -j2`. The configure step prints the selected modules; build presets are
not defined for profiles.

## Coverage

`cmake --preset coverage && cmake --build build/coverage -j2 && ctest --test-dir build/coverage`
then `gcovr -r . build/coverage` (gcovr is in the Nix default shell).

## Fuzzing — planned harnesses

`cmake --preset fuzz` builds libFuzzer harnesses under `fuzz/` with ASan/UBSan
(`CHRONOS_BUILD_FUZZ=ON`, Clang). No harness exists yet. Required targets: NTP packet decoder,
PTP message decoder, RFC 3339/ISO 8601 parsers, leap-seconds file parser, clock conversion
inputs, protocol and reference-management state machines. Each harness exercises production
code; corpora and crashes are kept per run.

## Cross and emulated execution

| Class | Command | Status |
|---|---|---|
| AArch64 Linux user mode | `nix develop .#aarch64 -c sh -c 'cmake --preset aarch64-linux && cmake --build build/aarch64-linux -j2 && ctest --test-dir build/aarch64-linux'` | Preset and toolchain file exist; tests run under `qemu-aarch64`. The toolchain file expects `aarch64-unknown-linux-gnu-*` compilers from the Nix shell. |
| ARM bare metal (Cortex-M, Cortex-A9) | `arm-cortex-m0plus`, `arm-cortex-m4`, `arm-cortex-m7`, `arm-cortex-a9` presets (Nix `.#arm` shell or `tools/setup/ubuntu.sh`) | Library cross-compilation only so far. **Planned**: firmware target and QEMU runner; acceptance demo (CHR-CMP-001) runs here: std/POSIX calls observed to follow a controlled Chronos clock, with size/stack/static-memory measurements. |
| Renode / RTOS host ports | — | **Planned** with the adapters. |

Cross-compilation and symbol inspection alone never count as execution evidence.

## Interoperability — planned

Local, controlled networks only (network namespaces or the simulator transport bridged to a
local daemon); never public servers. References: chrony, ntpd/NTPsec, linuxptp (`ptp4l`,
`phc2sys`), all in the Nix default shell. Each run records daemon versions and configuration,
Chronos commit and preset, and the measured offsets.

## Simulation and endurance

- **Deterministic simulation** (`sim` module, planned): virtual time, seeded randomness,
  expectations computed independently of the code under test. Accelerated runs (years of
  virtual time in minutes) are regression tests and carry the seed in the test name or log.
- **Wall-clock endurance**: real-time runs (hours or overnight) on host or target. They are
  reported separately from simulation and never substituted for it or vice versa. A short
  regression run is not a soak test.

## Performance

`cmake -B build/bench -DCMAKE_BUILD_TYPE=Release -DCHRONOS_BUILD_BENCHMARKS=ON && cmake --build
build/bench -j2 && build/bench/src/timekeeping/chronos_bench_timekeeper` reports median and p99
of per-batch averages for timekeeper operations. Host numbers characterise algorithms only;
no real-time guarantee is claimed from host or emulator results.

## Specification references

```
python3 tools/specs/fetch.py                  # populate references/cache/ (or $CHRONOS_SPEC_CACHE)
python3 tools/specs/fetch.py --verify         # checksums of cached documents
python3 tools/specs/fetch.py --check-metadata # RFC obsoletes/updates/errata still as recorded
python3 tools/specs/fetch.py --offline        # acquisition status table
```

`--check-metadata` failing means a new RFC updates or obsoletes a referenced one: review it,
update `tools/specs/manifest.json` and `docs/TRACEABILITY.md`.
