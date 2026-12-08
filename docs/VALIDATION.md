# Validation

How each class of validation is run, with the commands that exist in the repository. Every CI
job calls a script under `tools/ci/`, so a job is reproduced locally with the same command.
Toolchains: `sudo tools/setup/ubuntu.sh` (Ubuntu 24.04, apt), or the optional Nix shells.

A reported result names the commit, preset, toolchain versions and host. Simulation results
are never presented as wall-clock endurance, and host or emulator timings are never presented as
target latency guarantees.

## Continuous integration

| Workflow | Trigger | Jobs |
|---|---|---|
| `.github/workflows/ci.yml` | push, pull request, manual | one job per preset (`tools/ci/run_preset.sh <preset>`): host-debug, host-release, clang-debug, clang-release, asan, tsan, coverage, aarch64-linux, arm-cortex-m0plus, arm-cortex-m4, arm-cortex-m7, arm-cortex-a9, arm-qemu-mps2, arm-qemu-mps2-m3, arm-qemu-mps2-m7, arm-qemu-microbit, arm-qemu-vexpress-a9; fuzz smoke (`tools/ci/fuzz_smoke.sh 60`). Local draft check: `tools/ci/verify_workflows.sh` (no remote publish). |
| `.github/workflows/extended.yml` | weekly, manual | stress (`run_preset.sh stress`), benchmarks (`tools/ci/run_benchmarks.sh`), integration (RTOS simulator ports and daemon interop, `run_preset.sh integration` as root) |
| `.github/workflows/nix.yml` | manual only, failure allowed | host-debug inside `nix develop` |

The GitHub workflows have not been executed on GitHub yet; each job's command sequence has been
run locally on Ubuntu 24.04 (GCC 13.3, Clang 18.1, QEMU 8.2). ARM jobs append the module size
report to the job summary; the coverage job uploads an HTML report.

## Presets

| Preset | What runs | Notes |
|---|---|---|
| `host-debug` | every registered test except label `stress`: unit (label `unit`, `ctest -L unit`), audit, package, compile-fail; host-side QEMU Cortex-M firmware builds (mps2-an385/an386/an500, microbit); portable example | Default gate. GCC. |
| `clang-debug` | same with Clang | |
| `asan` | same under ASan + UBSan (`-fno-sanitize-recover=all`), plus the optional floating-point servo (`CHRONOS_DISCIPLINE_FLOAT`) | Package-consumer tests are skipped in sanitizer builds. |
| `tsan` | same under TSan | Concurrency tests: `seqlock.*`, `timekeeper_concurrency.*`, `timer_concurrency.*`, `compat_concurrency.*`, `pthread_lock.*`. |
| `coverage` | GCC `--coverage`; `run_preset.sh` writes `build/coverage/report/` with gcovr (library sources under `src/`, tests excluded) | |
| `aarch64-linux` | full test suite cross-compiled, executed under `qemu-aarch64` | User-mode emulation, not hardware. |
| `arm-cortex-m0plus`, `-m3`, `-m4`, `-m7`, `-a9` | library archives (MinSizeRel) built with `-Werror`; every archive and the header-template probe audited at build time | No execution. `arm-cortex-m3` is the base of `arm-qemu-mps2-m3` and has no CI job of its own. |
| `arm-qemu-mps2` | Cortex-M4F firmware under `qemu-system-arm` (MPS2-AN386): `qemu_std_chrono` (newlib), `qemu_std_chrono_picolibc`, `portable_clock_qemu`, `cortex_m_qemu` | Acceptance demo, see below. |
| `arm-qemu-mps2-m3` | `cortex_m_qemu` built for Cortex-M3 (soft float), run on MPS2-AN385 | The std-library demos and `portable_clock` are built only for M4 and M7. |
| `arm-qemu-mps2-m7` | `cortex_m_qemu`, `qemu_std_chrono`, `qemu_std_chrono_picolibc`, `portable_clock_qemu` built for Cortex-M7 (FPv5-D16), run on MPS2-AN500 | |
| `arm-qemu-microbit` | `cortex_m_qemu` built for Cortex-M0+ (Armv6-M), run on QEMU `microbit` (a Cortex-M0) | |
| `fuzz` | libFuzzer harnesses (Clang, ASan + UBSan) | Not a test preset; see Fuzzing. |
| `stress` | tests labelled `stress` only (`ctest --preset stress`) | GCC RelWithDebInfo. |
| `bench` | host benchmarks (no tests) | GCC Release. |
| `integration` | labels `freertos`, `threadx`, `interop` | Needs root, the daemons and `tools/ci/fetch_rtos_sources.sh`. |

Every test preset except `stress` and `integration` excludes the `stress` label. Interop tests
(label `interop`, registered with `NO_UNIT_LABEL`) exist only with `CHRONOS_INTEROP_TESTS=ON`,
which only the `integration` preset sets.

Warnings are errors (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
-Wold-style-cast` and more, `cmake/chronos.cmake`). Library targets build with `-fno-exceptions
-fno-rtti`. Tests use GoogleTest; time is injected (no real sleeps) except in the adapter tests
that exercise real OS clocks, and every defect fix carries a regression test.

## Independent numerical references

Expected values come from generators under `tools/refgen/` that share no code with the C++
implementation (Python integers, `fractions.Fraction`, or field extraction with `struct`).
Generated vectors are committed next to the tests that use them.

| Generator | Checks |
|---|---|
| `arith_vectors.py` | tick/ns conversion, rounding modes (`tests/vectors/arith_vectors.inc`) |
| `calendar_vectors.py` | civil date conversion, RFC 3339 parsing (`src/calendar/tests/vectors/`) |
| `ntp_time_vectors.py`, `ntp_mitigation_vectors.py` | NTP timestamp/era conversion, clock filter, selection |
| `ptp_delay_vectors.py`, `ptp_golden_vectors.py`, `ptp_capture.py` | PTP offset/delay arithmetic; decoder fields against linuxptp 4.0 captures (`src/ptp/tests/vectors/README.md`) |
| `gnss_time_vectors.py` | GPS week/time-of-week and rollover |
| `discipline_servo_model.py` | servo and slewer, bit for bit |
| `sim_vectors.py` | simulator random streams and oscillator phase |
| `tools/leapdata/gen_leap_table.py` | compiled-in leap table from IANA `leap-seconds.list` (hash verified; `calendar_default_leap_table_reproducible` regenerates it) |

## Allocation, exception and RTTI audit

`ctest -L audit` (every host preset) runs `tools/audit/check_symbols.py` over every module
archive and a probe object that includes every public header and the explicit template
instantiations in `tests/symbol_audit/`. Bare-metal presets run the same audit on every archive
and on the same header-template probe as part of the build. It fails on heap functions, `operator new/delete`, exception runtime,
`__dynamic_cast`, typeinfo, static-destructor registration, emitted RTTI and libatomic calls.
Modules declared `HOSTED` in `chronos_add_module` (`src/sim`, the Linux adapter) are host test
infrastructure and are not audited; `HOST_ONLY` modules are not built for bare metal.

## Package consumer

`ctest -L package` installs the build into a scratch prefix and builds and runs
`tools/package_consumer` with `find_package(chronos REQUIRED COMPONENTS timekeeping timers
timers_tickless)`; each component is an exported `chronos::<module>` target.

## Deployment profiles

`cmake --preset profile-<minimal|standalone|networked|precision> && cmake --build
build/profile-<name> -j2`. The configure step prints the selected modules. Not in CI.

## Fuzzing

`tools/ci/fuzz_smoke.sh [seconds]` builds preset `fuzz` and runs every harness for the given
time (CI: 60 s each), seeded from the committed corpora, with crash inputs written to
`build/fuzz/artifacts/`. A smoke run is a regression check, not a fuzzing campaign.

| Harness | Production code exercised |
|---|---|
| `chronos_fuzz_ntp` | packet parser, SNTP and NTP client response handling, server request handling |
| `chronos_fuzz_ptp_decode` | PTP message decode/encode round trip, TLV iteration |
| `chronos_fuzz_ptp_port` | PTP port receive path and state machine |
| `chronos_fuzz_calendar` | RFC 3339, RFC 9557 (IXDTF), ISO 8601 parsers, leap-seconds file parser |
| `chronos_fuzz_gnss_nmea` | NMEA framer, sentence parser, time-message extraction |
| `chronos_fuzz_gnss_pps` | PPS edge processing |

Not fuzzed: clock conversion inputs, timer queue operation sequences (covered instead by the
randomised model tests `timer_model.*`), discipline reference-management transitions.

## Cross and emulated execution

- **AArch64 Linux**: preset `aarch64-linux`; the whole suite runs under `qemu-aarch64`.
- **Cortex-M firmware**: `examples/cortex_m_qemu` (board kits in
  `src/adapters/cortex_m/board`) runs on mps2-an385 (M3), mps2-an386 (M4), mps2-an500 (M7) and
  microbit (M0), in the presets `arm-qemu-mps2-m3`, `arm-qemu-mps2`, `arm-qemu-mps2-m7` and
  `arm-qemu-microbit`. Each run uses `qemu-system-arm` with `-icount`: on
  MPS2 the timekeeper on SysTick (overflow-extended and RTOS-tick configurations) is updated
  from a CMSDK timer interrupt via `compare_clockevent` and checked against an independent
  free-running timer; the micro:bit firmware (`main_microbit.cpp`, Armv6-M) runs the
  timekeeper on SysTick with the update in the SysTick exception under PRIMASK, readers
  preempted continuously, checked against the nRF51 TIMER0 within 10 µs + 250 ppm.
- **Std-library acceptance demo** (preset `arm-qemu-mps2`): `examples/qemu_std_chrono` reads time
  only through `std::chrono::steady_clock`, `system_clock`, `std::time`, `clock_gettime`,
  `clock_settime`, `clock_getres`, `nanosleep` and `std::this_thread::sleep_for`, while the
  firmware steps realtime and changes frequency; `run_qemu.py` checks the transcript and that
  the standard entry points link to the Chronos hooks (newlib and picolibc). `portable_clock`
  is one source built for the Linux host (plain libc) and the MPS2 firmware (Chronos).
- **RTOS simulator ports** (preset `integration`): FreeRTOS POSIX port and ThreadX Linux port
  run the adapters with real kernels (`freertos_posix_*`, `threadx_linux_*`).
- No run on physical hardware has been made. Cross-compilation and symbol inspection alone are
  never counted as execution evidence.

## Interoperability

Preset `integration` with `CHRONOS_INTEROP_TESTS=ON`, local only (loopback, private network
namespaces, veth pairs); never public servers.

| Test | Peer |
|---|---|
| `ntp_interop.*`, `chronos_server_fixture.*` | chronyd (Ubuntu package, unpacked to `/opt/chrony`) as server and as client of the Chronos server |
| `ntp_interop_ntpd_client_netns` | NTPsec ntpd as client of the Chronos server inside a network namespace |
| `ptp_interop.*` | linuxptp ptp4l as master (Chronos slave) and as slave (Chronos master) over a veth pair |

The interop tests share interface names and run serially (`run_preset.sh integration` uses
`-j1`). They skip, rather than fail, when a daemon is missing: a skipped run is not evidence.

## Simulation and stress

- **Deterministic simulation** (`chronos::sim`): discrete-event virtual time; oscillators with
  offset, aging, temperature curves, random walk and frequency steps; simulated counters with
  width, direction, quantisation and read latency; clockevents with interrupt latency, jitter
  and lost interrupts; networks with delay, jitter, asymmetry, loss, duplication, reordering,
  partitions; reference clocks with steps, rate errors and leap seconds. Random streams are
  bit-identical across compilers and architectures (`determinism.golden_checksum`).
- **Stress** (label `stress`, `ctest --preset stress`): seeded accelerated runs, each printing
  its seed; `CHRONOS_STRESS_SCALE` lengthens the simulated durations and `CHRONOS_STRESS_SEED`
  replaces the seeds of `tests/stress/`.

| Test | Simulated span | Invariants |
|---|---|---|
| `stress_discipline` | 7 days: 32-bit counter, +42 ppm crystal with aging, daily 15–35 °C cycle on a quadratic curve, random walk; 20 µs reference noise; 6 h outage | monotonic and raw never decrease and stay within the rate bound; published `max_error` always contains the true realtime error; tracking error < 250 µs after convergence; one step, one holdover; same seed reproduces a bit-identical trace |
| `stress_timers` (heap, wheel, list) | 6 h each, ~4 million random arm/cancel/re-arm operations and ~10 million expiries through `tickless_service` on a simulated clockevent (latency, jitter, 0.2 % lost interrupts), frequency changes and realtime steps | no expiry after cancel, no duplicate one-shot, exact monotonic deadlines and periodic grids, never early on monotonic or realtime, lateness below the 100 ms backstop, no armed timer lost |
| `stress_leap_seconds` | 45 years (1971–2017), 32-bit 32.768 kHz counter, 27 leap seconds applied by stepping realtime | monotonic untouched; TAI continuous across every leap; TAI − realtime equals the calendar leap table; realtime-armed timers re-projected by each step |
| `sim_long_run` | 30 days, 32-bit and 16-bit counters with drift and temperature | exact counter extension across ~1.3 million wraps, closed-form drift |
| `chronos_timers_stress` | randomised model and concurrency tests at 40× scale | as `timer_model.*`, `timer_concurrency.*` |

**Wall-clock endurance** (two distinct campaigns):

| Kind | Launcher | Meaning |
|---|---|---|
| Repeated-stress soak | `tools/ci/run_wall_clock_soak.sh` | Re-runs accelerated stress binaries until a real deadline. Isolated build under `--out/build`, binary sha256 + commit in `provenance.txt`. Duration uses monotonic time. Preserve prior results as repeated-stress qualification. |
| Continuous endurance | `tools/ci/run_continuous_endurance.sh` | One process keeps the same timekeeper, timer queue and discipline state for the whole campaign (`continuous_endurance`). Check `$(cat ~/chronos-recovery/endurance-latest.path)/status`. |

Neither replaces silicon soaks. Elevated accelerated runs use `CHRONOS_STRESS_SCALE` with `tools/ci/run_preset.sh stress`.

## Performance and size

- `tools/ci/run_benchmarks.sh [--quick]` builds preset `bench` and prints a markdown report:
  `bench/` (clock read path, timer queue operations per index, NTP/PTP/RFC 3339/NMEA decoders)
  plus the module benchmarks `src/timers/bench` (index selection workloads) and
  `src/timekeeping/bench` (timekeeper on the host counter). Method: median and p99 of per-batch
  means (`bench/bench_harness.hpp`). Host figures only; no target timing has been measured.
- `tools/ci/size_report.py [build-dir ...]` prints text/data/bss per module archive for the ARM
  builds and the linked firmware images of the `arm-qemu-*` presets. Archive figures are upper bounds:
  firmware links only the sections it uses.

## Specification references

```
python3 tools/specs/fetch.py                  # populate references/cache/ (or $CHRONOS_SPEC_CACHE)
python3 tools/specs/fetch.py --verify         # checksums of cached documents
python3 tools/specs/fetch.py --check-metadata # RFC obsoletes/updates/errata still as recorded
python3 tools/specs/fetch.py --offline        # acquisition status table
```

`--check-metadata` failing means a new RFC updates or obsoletes a referenced one: review it,
update `tools/specs/manifest.json` and `docs/TRACEABILITY.md`.
