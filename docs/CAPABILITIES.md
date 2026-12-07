# Capability matrix

What Chronos does today, with its evidence and limits. Requirement IDs refer to
`docs/REQUIREMENTS.md`; tests and sources are listed in `docs/TRACEABILITY.md`.

| Status | Meaning |
|---|---|
| implemented+verified | Code with tests checked against an independent reference, a property/stress test, or a sanitizer run (GCC, Clang, ASan+UBSan, TSan). |
| implemented | Code with unit tests, without independent or stress verification. |
| experimental | Code present; behaviour or interface may change; not for production use. |
| contract | Interface declared and documented; no behaviour of its own. |
| planned | Required, no code yet. |
| unsupported | Deliberately not provided. |

Validated with: GCC 13.3 and Clang 18.1 on x86-64 Linux, presets `host-debug`, `clang-debug`,
`asan`, `tsan` (55 CTest tests in host presets, 51 in sanitizer presets; all pass).

## Core (`chronos::core`)

| Capability | Status | Limits |
|---|---|---|
| int64-ns durations, domain-tagged time points (raw_monotonic, monotonic, boottime, realtime, tai) | implemented | Cross-domain rejection is compile-time; no compile-fail test. |
| Exact tick↔ns conversion, 4 rounding modes, checked/saturating arithmetic | implemented+verified | Exact-rational Python reference vectors. |
| Multiply-shift scaling with declared input range and headroom, exact 128-bit fallback | implemented+verified | Property test of the error bound. |
| Portable 128-bit arithmetic (no `__int128` needed) | implemented+verified | Randomised comparison with native `__int128` on the host. |
| Fixed-point frequency offset (ppb << 16) | implemented | |
| Seqlock publication (single writer, lock-free readers) | implemented+verified | TSan stress test on x86-64 only (strong memory model); not yet run on a weakly ordered target. |
| Injected writer lock (`lock_interface`, `null_lock`) | contract | Platform locks come with adapters (planned). |
| Sync state, trust, leap indicator, clock quality vocabulary | implemented | |
| `clock_reader` read-only view for protocol modules | contract | Implemented by `timekeeper`. |

## Clocksource and clockevent

| Capability | Status | Limits |
|---|---|---|
| `clocksource` interface and `clocksource_info` (resolution, max observation interval at worst-case tolerance) | implemented+verified | |
| Software counter extension | implemented+verified | Correct only for observations < one counter period apart; longer gaps are undetectable by design. |
| Overflow-interrupt-assisted counter extension | implemented+verified | Randomised delayed-ISR test; correct only if the overflow ISR is delayed < one period. |
| Runtime clocksource frequency change (`frequency_may_change`) | implemented + verified | `timekeeper::set_source_frequency()` rescales without discontinuity; the integrator must call it at the rate switch (ticks counted in between are converted at the wrong rate). |
| Per-CPU counters (`per_cpu`) | unsupported | Flag declared; no cross-core handling. |
| Hardware capture (`hardware_capture`) | contract | Flag only. |
| `clockevent_device` alarm interface | contract | No driver, adapter or simulator implementation yet, so past-deadline and bound semantics are untested. |

## Timekeeping (`chronos::timekeeping`)

| Capability | Status | Limits |
|---|---|---|
| raw_monotonic, monotonic, boottime, realtime, TAI from one clocksource | implemented+verified | Narrow-counter exactness and monotonic property tests against exact models. |
| Frequency adjustment (bounded ppm), monotonic continuous and non-decreasing | implemented+verified | |
| Realtime step / set with policy (backward allowed, maximum step) | implemented+verified | |
| TAI only when offset supplied | implemented | Offset is caller-supplied; no leap-second table handling, and realtime does not apply leap insertion/deletion itself. |
| Suspend/resume with boottime | implemented | Running-counter path is correct only if the suspend is shorter than one counter period; otherwise the integrator must pass the measured duration. |
| Lock-free readers, bounded-retry `try_now` for ISRs | implemented+verified | TSan stress test on host. |
| `ticks_for` alarm deadline (never early) | implemented+verified | |
| Statistics (updates, late updates, steps) | implemented | |
| Host benchmark (`chronos_bench_timekeeper`) | implemented | Host numbers only; no target measurements. |

## Synchronisation contracts (`chronos::sync`)

| Capability | Status | Limits |
|---|---|---|
| `time_observation`, `observation_sink`, reference status | contract | Saturating total error tested; no producers or consumers yet. |
| `datagram_transport` contract, endpoint types | contract | No adapter implements it yet; conformance suite planned. |
| `null_transport` | implemented | |

## Build, packaging and tooling

| Capability | Status | Limits |
|---|---|---|
| Profiles minimal / standalone / networked / precision / full; per-module options with dependency closure | implemented | Profiles select modules that do not exist yet (timers, calendar, rtc, …); they configure and build with what exists. |
| API modes native / standard / hybrid | planned | Option exists; `compat` module not yet present. |
| Allocation / exception / RTTI symbol audit | implemented+verified | Covers compiled archives and listed template instantiations. |
| Installable package, out-of-tree `find_package(chronos)` | implemented+verified | |
| Spec acquisition (`tools/specs/fetch.py`, pinned manifest) | implemented | 35 documents downloaded with SHA-256; see manifest for paywalled/not-applicable entries. |
| Nix development shells | implemented | Optional; not required for host builds. |

## Platforms

| Capability | Status | Limits |
|---|---|---|
| x86-64 Linux host (GCC, Clang, sanitizers) | implemented+verified | |
| AArch64 Linux under qemu-aarch64 | implemented + verified | `aarch64-linux` preset with either the Nix `aarch64` shell or `tools/setup/ubuntu.sh`; 51/51 tests pass under qemu-aarch64 (emulation, not hardware). |
| ARM Cortex-M0+/M4F/M7 and Cortex-A9 (bare metal) | experimental | Library modules cross-compile with `-Werror` via `cmake/toolchains/arm-none-eabi.cmake` (`arm-cortex-*` presets); timekeeper text 5.7 KB on Cortex-M0+ (MinSizeRel). Nothing executed on ARM bare metal yet. |
| Freestanding (`-ffreestanding`) builds | unsupported | libstdc++ 13 does not provide `<chrono>` in freestanding mode and core uses it; builds need a hosted C++ library (e.g. newlib's libstdc++). |
| FreeRTOS, ThreadX, Zephyr, Cortex-A9, MINIX-style microkernel adapters | planned | |

## Planned modules

Software timers (`timers`), calendar/UTC/TAI and RFC 3339 (`calendar`), RTC (`rtc`),
calibration and discipline (`discipline`), NTP/SNTP (`ntp`), PTP (`ptp`), GNSS/PPS (`gnss`),
std C/C++/POSIX integration and the QEMU acceptance demo (`compat`), deterministic simulation
(`sim`), platform adapters (`adapters`), fuzz harnesses, interoperability runs. PTP, gPTP and
NMEA behaviour, when implemented, will be derived from public implementations and documented as
unverified against IEEE 1588, IEEE 802.1AS and NMEA 0183 (not acquired).
