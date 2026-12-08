# Capability matrix

What Chronos does today, with its evidence and limits. Requirement IDs refer to
`docs/REQUIREMENTS.md`; tests and sources are listed in `docs/TRACEABILITY.md`; how each kind of
evidence is produced is in `docs/VALIDATION.md`.

| Status | Meaning |
|---|---|
| implemented+verified | Code with tests checked against an independent reference (generator, captured peer traffic, interop with an independent implementation), a property/stress test, or a sanitizer run. |
| implemented | Code with unit tests, without independent or stress verification. |
| experimental | Code present; behaviour or interface may change; not for production use. |
| contract | Interface declared and documented; no behaviour of its own. |
| unsupported | Not provided. |

Validated with GCC 13.3 and Clang 18.1 on x86-64 Ubuntu 24.04; presets `host-debug`,
`clang-debug`, `asan`, `tsan`, `coverage`, `aarch64-linux` (qemu-aarch64 8.2), the four
`arm-cortex-*` builds, `arm-qemu-mps2`, `arm-qemu-mps2-m3`, `arm-qemu-mps2-m7`,
`arm-qemu-microbit` (qemu-system-arm 8.2), `fuzz`, `stress`, `integration`.
All execution evidence is from host, emulator or RTOS simulator ports; nothing has run on
physical hardware.

PTP, gPTP and NMEA behaviour is derived from public implementations and documentation (linuxptp,
Linux, gpsd, chrony), cited per behaviour in the headers, and is not verified against IEEE 1588,
IEEE 802.1AS or NMEA 0183, which were not acquired. No conformance to those standards is claimed.

## Core, clocksource, clockevent

| Capability | Status | Limits |
|---|---|---|
| int64-ns durations, domain-tagged time points; cross-domain arithmetic rejected at compile time | implemented+verified | Compile-fail tests. |
| Exact tick↔ns conversion, 4 rounding modes, checked/saturating arithmetic | implemented+verified | Exact-rational Python reference vectors. |
| Multiply-shift scaling with declared range and headroom, exact 128-bit fallback; portable 128-bit | implemented+verified | Property test; portable path re-run without `__int128`. |
| Seqlock publication (single writer, lock-free readers, bounded `try_read`) | implemented+verified | TSan on x86-64 and functional tests under qemu-aarch64; no TSan run on a weakly ordered CPU. |
| Software and overflow-interrupt-assisted counter extension | implemented+verified | Software extension only for observations < one counter period apart (by design). 30-day simulation over 1.3 million wraps. |
| `clocksource` / `clockevent_device` interfaces | contract | Implemented by adapters and the simulator. |
| Per-CPU counters | unsupported | Flag only. |

## Timekeeping (`chronos::timekeeping`)

| Capability | Status | Limits |
|---|---|---|
| raw_monotonic, monotonic, boottime, realtime, TAI from one clocksource | implemented+verified | Exact-model and property tests; 7-day disciplined and 45-year leap-second simulations. |
| Frequency adjustment (bounded ppm), realtime step/set with policy, runtime clocksource rate change | implemented+verified | |
| TAI when the offset is supplied | implemented+verified | Leap seconds are applied by the integrator (realtime step + new offset); the timekeeper does not schedule them itself. |
| Suspend/resume with boottime | implemented | Running-counter path correct only for suspends shorter than one counter period. |
| Lock-free readers, bounded-retry `try_now` for ISRs, `ticks_for` alarm deadlines (never early) | implemented+verified | TSan stress; QEMU Cortex-M firmware with an ISR writer. |

## Timers (`chronos::timers`, `chronos::timers_tickless`)

| Capability | Status | Limits |
|---|---|---|
| One-shot/periodic, monotonic, relative and realtime-absolute deadlines; generation-safe handles; capacity exhaustion | implemented+verified | Randomised model tests against a reference model; stress over ~4 million operations per index. |
| Periodic policies skip, catch_up (bounded), coalesce (POSIX overrun) | implemented+verified | |
| Realtime re-projection on realtime steps | implemented+verified | Integrator calls `set_realtime_offset()` (or `sync_realtime()`) after a step. |
| Expiry separated from execution; callback dispatch with budget; cancel/destroy lifetime rules | implemented+verified | TSan concurrency tests. |
| Heap, hierarchical wheel and sorted-list indices | implemented+verified | Heap is the default (benchmarks). List is O(n) insert. Deadlines before the wheel base go on a sorted overdue list (O(overdue), typically tiny after a realtime step); they no longer force an O(n) rebuild of the wheel. |
| Tickless glue: clockevent programming (never early, clamped to device range), ISR wake-up flag, service loop | implemented+verified | Simulated clockevent with latency, jitter and lost interrupts. A lost interrupt is recovered only by a later wake-up the integrator provides. |
| Lateness statistics | implemented | |

## Calendar (`chronos::calendar`)

| Capability | Status | Limits |
|---|---|---|
| Gregorian civil ↔ POSIX for the full int64 second range, ISO week dates | implemented+verified | Independent reference vectors; `std::chrono` cross-check. |
| RFC 3339 parse/format; RFC 9557 (IXDTF) suffix parse; ISO 8601 subset | implemented+verified | Fuzzed. No time zone database: IXDTF zone names are carried, not resolved. |
| Leap table: POSIX/UTC/TAI/GPS conversion, 23:59:60 naming, negative leap seconds, expiry | implemented+verified | Compiled-in IANA table (expires 2027-06-28); missing or expired data is reported, never guessed. |
| IANA `leap-seconds.list` parser with SHA-1 hash check | implemented+verified | Fuzzed. |

## Synchronisation, discipline and references

| Capability | Status | Limits |
|---|---|---|
| `time_observation`, `observation_sink`, `datagram_transport` contracts; transport contract suite | contract / implemented+verified | Contract suite runs against the simulator and the Linux UDP transport. `time_observation::delay` is diagnostic only and protocol-specific (NTP round-trip delay, PTP mean one-way path delay); it is not comparable across protocols and error bounds come from `uncertainty`. An unknown error is `sync::k_unknown_error`. `derived` marks flywheel / message-only estimates. |
| Discipline engine: validation, outlier filter, interval intersection, selection, fixed-point PI servo with acquisition fit, slewer, step policy (never / initial / always), panic threshold | implemented+verified | Servo and slewer match an independent Python model bit for bit; closed-loop scenarios; 7-day stress with temperature drift. |
| Holdover with growing error bound; honest `clock_quality` (state, trust, stratum, max/est error) | implemented+verified | Stress checks the published `max_error` against the true error every simulated second. Stratum is 16 when unlocked; otherwise the selected (or last holdover) sample's stratum. Holdover retains last trust until expiry (`docs/SECURITY.md`); state and trust stay independent (CHR-SEC-004). |
| Temperature compensation (injected sensor and model), calibration export/import | implemented | |
| Optional floating-point servo (`CHRONOS_DISCIPLINE_FLOAT`) | implemented | Run in the `asan` preset only. |
| RTC boot estimate, write-back policy, RTC calibration, CRC-protected two-slot persistent state | implemented+verified | Bit-flip and torn-write tests. No real RTC driver. |

## NTP and SNTP (`chronos::ntp`)

| Capability | Status | Limits |
|---|---|---|
| NTPv4 packet, extension field (RFC 7822) and MAC trailer parsing/encoding; bounded parse limits | implemented+verified | Fuzzed. |
| Timestamps with explicit era pivot (2036 rollover) | implemented+verified | Independent reference vectors. |
| SNTP client: on-wire validation, replay/bogus-origin rejection, KoD DENY/RSTR/RATE, backoff, burst, transport loss/recovery | implemented+verified | Interop with chronyd. |
| NTP client: clock filter, selection/cluster/combine over several servers | implemented+verified | Independent reference vectors; RFC 5905 §11.3 clock discipline is not used (the discipline module steers the clock). |
| NTP server: mode 4 replies, rate limiting with KoD RATE, MAC/crypto-NAK | implemented+verified | Interop: chronyd and NTPsec ntpd as clients. |
| Symmetric-key MAC through an injected provider | implemented | Chronos contains no cipher. |
| NTS client extension fields (RFC 8915 §5) + NTS-KE records | experimental+unit+fuzz+sim-peer | Unit/fuzz/sim-peer for §5; NTS-KE application records over injected `secure_stream`/`nts_exporter` (`nts_ke.*`). TLS handshake still integrator-owned; no in-tree TLS. Toy AEAD remains test-only. NTS server side not in-tree. |
| Interleaved mode (RFC 9769), broadcast, symmetric modes, NTP-over-PTP (RFC 10030) | unsupported | |

## PTP (`chronos::ptp`)

| Capability | Status | Limits |
|---|---|---|
| Message encode/decode (all v2 message types, TLV suffix) | implemented+verified | Field values checked against linuxptp 4.0 captures; fuzzed. |
| Ordinary clock, one port: BMCA and state machines as linuxptp, slave with one-/two-step Sync, E2E and P2P delay; master with two-step Sync, Announce, Delay_Resp | implemented+verified | Interop with ptp4l (both directions) over a veth pair, software timestamps. Multicast only. |
| Hardware timestamp correlation (`linear_correlator`) | implemented | Synthetic samples only; no NIC/PHC timestamping validated. |
| Boundary and transparent clocks, 802.1AS/gPTP, unicast negotiation, management responses, one-step master, authentication, asymmetry correction | unsupported | |

## GNSS and PPS (`chronos::gnss`)

| Capability | Status | Limits |
|---|---|---|
| NMEA framer and strict parser (RMC, ZDA, GGA, GSA) | implemented+verified | gpsd log excerpts; fuzzed. Derived from gpsd documentation. |
| GPS week/time-of-week ↔ UTC, week rollover with pivot | implemented+verified | Independent vectors. IS-GPS-200 not consulted. |
| PPS edge processing: missing/extra/duplicate edges, frequency estimate, jitter, holdover | implemented+verified | Fuzzed; seeded noise tests. No capture driver. |
| Pulse-to-second association with confirmation, off-by-one rejection, leap seconds | implemented | |
| PPS + message and external-pulse reference producers | implemented+verified | Flywheel and message-only samples set `time_observation::derived`. |

## Standard library and POSIX integration (`chronos::compat`)

| Capability | Status | Limits |
|---|---|---|
| Native C API: `chronos_clock_gettime/getres/settime`, `chronos_gettimeofday`, `chronos_time`, `chronos_nanosleep`, `chronos_clock_nanosleep` over a registered provider | implemented+verified | TSan registration/settime races. ENOSYS when nothing is registered; never falls back to host time. |
| Standard-mode hooks for arm-none-eabi newlib and picolibc: `time`, `gettimeofday`, `clock_gettime/getres/settime`, `nanosleep`, `clock_nanosleep`, `sleep`, `usleep`; `std::chrono::steady_clock::now` via `--wrap` | implemented+verified | QEMU MPS2-AN386 acceptance demo: values follow a controlled Chronos clock across realtime steps and frequency changes; link map checked. GCC 13.2 Arm libstdc++ only. |
| POSIX timers as a native C API: `chronos_timer_create/settime/gettime/getoverrun/delete` (`compat/posix_timer.h`) over a bounded pool (`static_posix_timer_pool`, `register_posix_timer_pool`) | implemented | CLOCK_MONOTONIC and CLOCK_REALTIME only. No signals: notification is `CHRONOS_SIGEV_NONE` or `CHRONOS_SIGEV_CALLBACK`, called synchronously from the context that dispatches the pool's timer queue, never from an interrupt. Periodic timers coalesce missed periods into the overrun count. Unit tests only. |
| Standard-mode `timer_create/settime/gettime/getoverrun/delete` hooks (newlib/picolibc) | implemented | SIGEV_NONE only (no signals; callback notification stays on the native Chronos API). Linked into `chronos::compat_newlib` / `compat_picolibc` when timers are enabled. |
| Hybrid mode (native and standard calls share one provider) | implemented | |
| Host Linux libc override | unsupported | By design (CHR-CMP-005). |

## Platforms and adapters

| Capability | Status | Limits |
|---|---|---|
| x86-64 Linux: clock_gettime clocksource, timerfd clockevent, pthread lock, UDP transport (IPv4/IPv6, software timestamps, random source ports) | implemented+verified | Transport contract suite; interop runs. timerfd `set_handler(nullptr)` is atomic and waits out in-flight callbacks (cross-thread CHR-CE-004). |
| AArch64 Linux | implemented+verified | Full suite under qemu-aarch64 (emulation). |
| AArch64 generic timer clocksource/clockevent | implemented | EL0 counter read drives a timekeeper under qemu-aarch64 (user mode); the virtual-timer compare path is tested only with injected registers. |
| Cortex-M SysTick (overflow-extended and RTOS-tick), PRIMASK/BASEPRI locks, compare-timer clockevent (CMSDK binding) | implemented+verified | QEMU mps2-an385/an386/an500 and microbit firmware. |
| Cortex-M DWT cycle-counter clocksource | implemented | Host logic test only; QEMU does not model CYCCNT. |
| Cortex-M0+/M3/M4/M7, Cortex-A9 bare-metal library builds | implemented+verified | M0+/M3/M4/M7 firmware under QEMU; Cortex-A9 under `arm-qemu-vexpress-a9` exercises global/private timer, GIC, VBAR IRQ (PPI 27), and timekeeper. Sizes: `tools/ci/size_report.py`. |
| Cortex-A9 MPCore global timer / private timer / GIC helpers | implemented+verified | Host logic tests; QEMU vexpress-a9 with VFP enable, VBAR IRQ delivery (PPI 27), timekeeper + cpsr_irq_lock. Firmware ~10 KiB text. |
| FreeRTOS: critical-section/ISR/mutex locks, tick clocksource, tick-hook and tickless-idle driver | implemented+verified | FreeRTOS POSIX simulator port only. |
| ThreadX: interrupt-control and mutex locks, tick clocksource, update loop | implemented+verified | ThreadX Linux simulation port only. |
| Zephyr: cycle clocksource (`k_cycle_get_64`), irq_lock/k_mutex, k_timer oneshot clockevent, timekeeper | implemented+verified | EXTRA_ZEPHYR_MODULES + `native_sim/native/64` smoke (`tools/ci/run_zephyr_native_sim.sh`, CHRONOS-ZEPHYR PASS). NCS/Zephyr 4.2.99 host toolchain. |
| MINIX-style microkernel, RP2040, ESP32, multicore cross-core writers | unsupported | Not implemented. Cortex-A split sketched in `docs/design/cortex-a-microkernel-split.md` (docs only). |
| Freestanding (`-ffreestanding`) builds | implemented+verified | Preset `freestanding-core` / `tools/ci/check_freestanding.sh`: `CHRONOS_FREESTANDING` selects a Chronos duration/time_point shim (no `<chrono>`). Hosted targets keep `std::chrono`. Bare-metal with hosted libstdc++/picolibc remains the default product path. |

## Build, tooling and evidence

| Capability | Status | Limits |
|---|---|---|
| Profiles minimal / standalone / networked / precision / full; per-module options with dependency closure | implemented+verified | Configure+build presets exercised locally; minimal omits calendar/ntp/ptp/gnss/sim. Not yet a CI job. |
| Allocation / exception / RTTI / libatomic symbol audit (host and bare-metal) | implemented+verified | Covers archives and a probe that includes every public header plus listed template instantiations, on host and bare-metal builds. Modules declared `HOSTED` (simulator, Linux adapter) are exempt. |
| Installable package, `find_package(chronos [COMPONENTS <module>...])` | implemented+verified | Components are the exported `chronos::<module>` targets of the installed profile. |
| Deterministic simulator (`chronos::sim`) | implemented+verified | Host-only test infrastructure (allocates, uses `std::function`). |
| Stress runs, host benchmarks, ARM size report, CI workflows | implemented | CI workflow drafts verified locally (`tools/ci/verify_workflows.sh`, yamllint; actionlint optional); not yet executed on GitHub. Matrix includes `arm-qemu-vexpress-a9`. Host benchmarks; ARM size_report includes cortex-a9 archives and vexpress firmware (~9.3 KiB text). Accelerated stress via `ctest --preset stress` / `tools/ci/run_preset.sh stress`. Wall-clock soak wrapper: `tools/ci/run_wall_clock_soak.sh`. Local source archive: `tools/ci/make_source_archive.sh`. No silicon interrupt-latency/stack watermarks yet. No remote publication. |
| Security / trust-model documentation | implemented | `docs/SECURITY.md` — boundaries, incorrect-time impact, non-goals. Not a third-party audit. |
| Spec acquisition (`tools/specs/fetch.py`, pinned manifest) | implemented | Paywalled standards recorded as not acquired. |
| Nix development shells | implemented | Optional. |
