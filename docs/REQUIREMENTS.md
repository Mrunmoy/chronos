# Chronos product requirements

Durable product requirements with testable acceptance criteria. IDs are stable: never renumber;
retire an ID by marking it withdrawn. `docs/TRACEABILITY.md` maps IDs to specifications, modules
and tests; `docs/CAPABILITIES.md` records what is implemented today.

Conventions: "library code" is everything under `src/` except `src/sim`, `src/adapters/linux`
and tests. "Monotonic" without qualifier means the disciplined `monotonic` clock.

## General (CHR-GEN)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-GEN-001 | C++20; library code uses no dynamic allocation, exceptions or RTTI. | Symbol audit (`ctest -L audit`) passes for every compiled module and for a probe object instantiating every public header and listed template. |
| CHR-GEN-002 | Core modules are freestanding-friendly: only the headers allowed by CODING_STANDARD, no OS headers. | Core, clocksource, clockevent and timekeeping build and run on an ARM bare-metal target (arm-none-eabi, no OS); header scan finds no other includes. |
| CHR-GEN-003 | All memory is caller-owned; every queue, table, loop and retry is bounded by a compile-time or caller-supplied capacity. | Review checklist item per module; capacity-exhaustion test for every container-like component returns an error, never grows. |
| CHR-GEN-004 | Errors are explicit: `errc` / `result<T>`, `[[nodiscard]]` on results callers must inspect. | Build with `-Werror` passes; tests cover each documented error return. |
| CHR-GEN-005 | Modules are independently selectable with one-way dependencies and no cycles (graph in ARCHITECTURE.md). | Each module configures and builds alone with only its declared dependency closure (`-DCHRONOS_WITH_<M>=ON`, profile minimal). |
| CHR-GEN-006 | No mandatory OS, network stack or ecosystem library (Elysium, Charon, Iris, Hephaestus, Atlas, Vortex). | Minimal and standalone profiles link with no external library besides the C++ runtime; dependency scan of exported CMake targets. |
| CHR-GEN-007 | Chronos owns no threads and no scheduler; integrators drive it through explicit entry points. | No thread creation or blocking primitive in library code (symbol audit / review). |
| CHR-GEN-008 | Deterministic behaviour where achievable: identical inputs (counter readings, observations, calls) produce identical outputs. | Simulation runs with a fixed seed reproduce bit-identical traces. |

## Time representation and arithmetic (CHR-ARITH)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-ARITH-001 | Canonical duration is signed int64 nanoseconds; `std::chrono` durations/time points are used. | `chronos::nanoseconds` is `std::chrono::duration<int64_t, std::nano>`. |
| CHR-ARITH-002 | Timestamps carry their clock domain in the type; arithmetic across domains does not compile. | Compile-fail check: subtracting `monotonic_time` from `realtime_time` is rejected. |
| CHR-ARITH-003 | Tick/ns conversion is exact for all 64-bit inputs, with explicit rounding (toward zero, nearest, down, up). | Matches exact-rational Python reference vectors (`tools/refgen/arith_vectors.py`) for every rounding mode. |
| CHR-ARITH-004 | Overflow is detected (checked) or clamped (saturating); never silent wrap. | Boundary tests at INT64 limits return `errc::overflow` or saturate as documented. |
| CHR-ARITH-005 | Hot-path conversion uses multiply-shift with a declared maximum input and adjustment headroom; inputs beyond it fall back to exact 128-bit math. | Property test: scale error bound holds over the declared range; inputs above max_input equal the exact result. |
| CHR-ARITH-006 | No dependence on native 128-bit integers or an FPU. | Test suite passes with `CHRONOS_PORTABLE_U128` forced; core read path contains no floating point. |
| CHR-ARITH-007 | Frequency corrections are fixed point (ppb << 16). | `frequency_offset::from_ppb(n).ppb() == n` for the supported range. |
| CHR-ARITH-008 | Counter wrap arithmetic is width-aware for 1..64-bit counters. | `counter_delta` tests across wrap for narrow and full-width masks. |
| CHR-ARITH-009 | Uncertainty is explicit: timestamps and observations carry error bounds that propagate saturating. | `time_observation::total_error()` saturates instead of overflowing. |

## Clocksource and counter extension (CHR-CS)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-CS-001 | Counter reading ("what time is it") is separate from alarms ("notify me later"). | `clocksource` exposes only `read()` and `info()`. |
| CHR-CS-002 | A clocksource describes frequency, width, direction, flags (suspend, frequency change, capture, per-CPU, stability), read latency and tolerance. | `clocksource_info` fields present; resolution rounds up. |
| CHR-CS-003 | `read()` returns an up-counting value masked to the declared width, non-blocking, callable from any permitted context. | Adapter conformance test reads concurrently from multiple threads/ISR simulation. |
| CHR-CS-004 | The maximum observation interval for software wrap handling is computed at the fastest tolerated oscillator rate. | `max_observation_interval()` accounts for `frequency_tolerance_ppm`. |
| CHR-CS-005 | Software extension is correct when observations are closer than one counter period, and does not claim to recover longer gaps. | Test: many wraps tracked exactly; a gap of one full period is documented as undetectable. |
| CHR-CS-006 | Overflow-interrupt-assisted extension resolves the wrap/pending-interrupt race using the hardware pending flag. | Randomised test with delayed ISR yields a monotonic 64-bit timeline. |
| CHR-CS-007 | Runtime frequency changes of a clocksource are handled by re-scaling without a time discontinuity. | Test: frequency change mid-interval keeps monotonic continuous and non-decreasing. |

## Clockevent (CHR-CE)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-CE-001 | Alarms are programmed as absolute deadlines in the paired clocksource's ticks. | `clockevent_device::program(ticks)` contract. |
| CHR-CE-002 | A deadline in the past fires immediately; it is never dropped. | Adapter/sim conformance test programs a past deadline and observes one expiry. |
| CHR-CE-003 | Deadlines outside [min_delta, max_delta] return `out_of_range`; callers clamp and re-arm. | Conformance test for both bounds. |
| CHR-CE-004 | After `set_handler(nullptr)` returns, the old handler is never invoked. | Conformance test with expiry racing handler removal. |
| CHR-CE-005 | Conversions to alarm ticks round so an alarm never fires early. | `timekeeper::ticks_for` test: computed tick is never early and is tight (within one tick). |

## System clocks and timekeeping (CHR-TK)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-TK-001 | Provide raw_monotonic, monotonic, boottime, realtime and TAI clocks from one clocksource. | `timekeeper` readers for each `clock_id`. |
| CHR-TK-002 | raw_monotonic is never adjusted; monotonic is frequency/slew adjusted only and never steps or decreases. | Property test: random frequency changes and realtime steps never make monotonic decrease; raw unaffected by frequency changes. |
| CHR-TK-003 | Realtime steps follow an explicit policy (backward allowed, maximum step) and never move monotonic. | Test: rejected steps leave realtime unchanged; accepted steps leave monotonic unchanged. |
| CHR-TK-004 | TAI is available only when the TAI−UTC offset is known. | `tai_now()` returns `errc::unsynchronised` until `set_tai_offset`. |
| CHR-TK-005 | Boottime includes suspended time only when the platform supplies it (running counter or measured duration); otherwise it is flagged incomplete. | Suspend/resume tests for each case. |
| CHR-TK-006 | Readers are lock-free and see consistent snapshots; writers are serialised by an injected lock; ISR readers use bounded-retry reads. | Concurrency stress test clean under TSan; `try_now` returns `errc::retry` instead of spinning unboundedly. |
| CHR-TK-007 | Narrow counters are tracked exactly over arbitrarily many wraps when `update()` meets the declared interval; a late update within 2× the interval stays exact. | Tests with 16/24/32-bit counters against an exact model. |
| CHR-TK-008 | Clock quality reports sync state (uninitialised, unsynchronised, acquiring, synchronised, holdover, degraded, faulted), trust, leap state and error bounds separately. | `clock_quality` defaults are untrustworthy (`uninitialised`, `untrusted`, max error). |
| CHR-TK-009 | Unknown UTC is distinct from valid monotonic: realtime starts uninitialised and Chronos never upgrades trust on its own. | Fresh timekeeper reports `uninitialised` with infinite error; only explicit calls change quality. |
| CHR-TK-010 | Configuration errors (update interval ≥ counter observation limit, zero frequency, excessive adjustment bound) are rejected at init. | `init()` returns `errc::invalid_argument` for each case. |

## Software timers and deadlines (CHR-TMR)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-TMR-001 | One-shot and periodic timers with absolute and relative deadlines, cancel and reschedule. | Unit tests for each operation against a virtual clock. |
| CHR-TMR-002 | Handles are generation-safe: a stale handle never affects a reused slot. | Test: cancel with a stale handle after slot reuse returns an error and leaves the new timer armed. |
| CHR-TMR-003 | Capacity is caller-configured; exhaustion returns an error. | Test fills capacity and checks the error, then recovers after cancels. |
| CHR-TMR-004 | Next-deadline query and process-expired entry point support tickless operation; expiration is separated from callback execution. | Test drives timers only via `next_deadline()`/process calls; no callback runs inside the ISR-side path. |
| CHR-TMR-005 | Missed deadlines are reported; periodic timers apply a configured skip or catch-up policy. | Tests with a late processing call for each policy. |
| CHR-TMR-006 | Cancellation and callback-lifetime semantics are precise: after cancel returns, the callback will not start. | Concurrent cancel/expire stress test clean under TSan. |
| CHR-TMR-007 | Jitter and expiration statistics are recorded with bounded storage. | Stats test on a deterministic schedule. |
| CHR-TMR-008 | The data structure is chosen by measurement (heap, ordered queue or wheel). | Benchmark report with insert/cancel/expire latency for each candidate. |

## Calibration and discipline (CHR-DSC)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-DSC-001 | Estimate offset, frequency and drift from observations; apply fixed-point frequency adjustment within a slew limit. | Simulation: converges within the configured bound for a known frequency error. |
| CHR-DSC-002 | Initial step and later corrections follow explicit policy (step threshold, backward steps, large initial offset). | Tests per policy branch. |
| CHR-DSC-003 | Holdover uses the last frequency estimate and grows the error bound with time since the last valid reference. | Simulation of reference loss: reported bound always contains true error. |
| CHR-DSC-004 | Outliers are rejected; reference freshness and quality drive selection. | Simulation with injected outliers and stale references. |
| CHR-DSC-005 | Monotonic stays non-decreasing during discipline; no adjustment exceeds the configured maximum. | Property test under random observation sequences. |
| CHR-DSC-006 | Floating point is optional (`CHRONOS_DISCIPLINE_FLOAT`); integer build is complete. | Integer-only build passes the same convergence tests. |
| CHR-DSC-007 | Calibration state can be exported/imported (optional persistence through an injected store). | Round-trip test. |
| CHR-DSC-008 | No accuracy is reported beyond measured uncertainty. | Reported `max_error` ≥ true error in every simulation scenario. |

## References and transport (CHR-REF)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-REF-001 | Every reference (RTC, NTP, PTP, GNSS/PPS, external pulse, manual, virtual, custom) is optional and injected; producers report `time_observation`s and never touch local clocks. | Protocol modules link without `timekeeping`. |
| CHR-REF-002 | Observations pair a local monotonic instant with reference UTC and explicit error bounds (uncertainty, path delay, root error). | Contract header; producer tests check every field. |
| CHR-REF-003 | Transport is pluggable; no sockets, lwIP or Charon dependency. | `ntp`/`ptp` modules build against `sync::datagram_transport` only. |
| CHR-REF-004 | `send()` copies the payload; `ok` means accepted; each accepted request completes exactly once; drops are reported as errors, never as sent. | Transport conformance suite run against every adapter and the simulator. |
| CHR-REF-005 | Transports never queue unboundedly (`would_block`), and an absent link fails fast (`unavailable`). | `null_transport` never reports success; adapter queue-full test. |
| CHR-REF-006 | At most one observer; `detach()` returns only when no callback is running or will start; callbacks never run in hard IRQ context. | Attach/detach race stress test clean under TSan. |
| CHR-REF-007 | Software and hardware timestamps are distinguished; hardware timestamps are correlated to the local timeline before use. | Tests reject uncorrelated hardware timestamps. |

## Network synchronisation lifecycle (CHR-NET)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-NET-001 | Monotonic time and timers work at boot with no network and no reference. | Minimal-profile example runs with `null_transport`. |
| CHR-NET-002 | Realtime may be seeded from RTC/persistent storage but stays unsynchronised until a trusted reference is applied. | Quality after RTC seed is `unsynchronised`. |
| CHR-NET-003 | Sync policies: disabled, on connectivity, periodic, adaptive polling, on demand, continuous; holdover after loss; resume on reconnect. | Simulation runs each policy through connect/disconnect/reconnect. |
| CHR-NET-004 | Retry and backoff are bounded and configurable; polling follows protocol rules. | Test: retry count and interval never exceed configuration. |
| CHR-NET-005 | Servers are configured by the integrator; no public server is hard-coded. | Source scan finds no default server host names or addresses. |

## NTP and SNTP (CHR-NTP)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-NTP-001 | Encode/decode NTPv4 packets (header, extension fields per RFC 7822 / RFC 9748 registries) with malformed-input rejection. | Round-trip tests; fuzz harness on the decoder with no sanitizer findings. |
| CHR-NTP-002 | Timestamp and era handling (64-bit NTP timestamps, short format, era rollover in 2036). | Conversion tests across the era boundary against an independent reference. |
| CHR-NTP-003 | Client exchange computes offset and delay from four timestamps; originate/replay validation, KoD (DENY, RSTR, RATE) handling and rate limiting. | Tests per RFC 5905 rule including bogus/duplicate/replayed packets. |
| CHR-NTP-004 | Minimal SNTP client is separate from the full filter/select/cluster/discipline implementation and claims no full NTP conformance. | Separate targets/types; documentation states the scope. |
| CHR-NTP-005 | Multiple sources, reachability register, selection and server mode. | Simulation with falsetickers selects truechimers. |
| CHR-NTP-006 | Authentication via injected MAC (RFC 8573 AES-CMAC) and NTS (RFC 8915) interfaces; Chronos implements no TLS or cipher. | Tests with a test MAC provider; NTS cookie handling against RFC 8915 test cases. |
| CHR-NTP-007 | Interleaved mode (RFC 9769) where supported by the transport's timestamps. | Interop test against chrony in interleaved mode. |
| CHR-NTP-008 | Client source-port randomisation is the transport's responsibility (RFC 9109); the protocol never assumes source port 123. | Adapter test checks port selection. |
| CHR-NTP-009 | Interoperates with independent implementations (chrony, ntpd/NTPsec) in a local controlled network; no load on public servers in tests. | Interop run logs pinned to commit and tool versions. |

## PTP (CHR-PTP)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-PTP-001 | Optional, transport-independent PTP ordinary clock with documented scope; behaviour derived from public implementations (linuxptp, Linux) and marked unverified against IEEE 1588 / 802.1AS. | Scope statement in the module header names the source and revision of each behaviour. |
| CHR-PTP-002 | Message encode/decode, clock identity, Announce, BMCA, Sync/Follow_Up (one- and two-step), E2E and P2P delay, sequence tracking, correction fields, timeouts and recovery. | Unit tests per message; interop against linuxptp in a virtual network. |
| CHR-PTP-003 | Hardware timestamp correlation; software and hardware timestamp results are reported separately. | Tests with simulated hardware clock domains. |
| CHR-PTP-004 | Only features justified by available specifications and platforms are advertised. | Capability matrix lists each PTP feature with its status. |

## GNSS, PPS and external sync (CHR-GNSS)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-GNSS-001 | PPS capture correlation with configurable polarity; missing-pulse detection; sequence validation; frequency estimation; holdover. | Simulation with missing, extra and jittered pulses. |
| CHR-GNSS-002 | Correct pulse-to-second association with delayed time messages; wrong association is detected. | Test injects off-by-one-second metadata and expects rejection. |
| CHR-GNSS-003 | Hardware capture and GNSS drivers are outside the portable core; standard message interfaces only. | `gnss` module has no UART/driver dependency. |
| CHR-GNSS-004 | GPS time handling (week rollover, GPS−UTC leap seconds) per IS-GPS-200. | Tests at week-number rollover dates. |

## Calendar, UTC and TAI (CHR-CAL)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-CAL-001 | Allocation-free Gregorian conversion for pre- and post-epoch dates, Y2038-safe. | Tests against an independent reference across ±10 000 years. |
| CHR-CAL-002 | RFC 3339 (and RFC 9557 suffix-aware) parse/format with explicit offsets. | Grammar tests including invalid inputs; fuzzed parser. |
| CHR-CAL-003 | UTC↔TAI using caller-provided leap data; defined behaviour when data is missing or expired. | Tests with leap-seconds.list fixtures, expired file and no file. |
| CHR-CAL-004 | POSIX time, UTC and TAI are distinct types/conversions. | Compile-time domain separation. |
| CHR-CAL-005 | NTP era rollover handled in calendar conversions. | Tests at 2036-02-07. |
| CHR-CAL-006 | No time zone database in minimal builds; std calendar types reused where adequate. | Minimal profile links no tz data. |

## Standard library and POSIX integration (CHR-CMP)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-CMP-001 | On embedded toolchains, the actual `time()`, `gettimeofday()`, `std::time()`, `std::chrono::steady_clock::now()` and `system_clock::now()` read Chronos (Newlib, Picolibc, ARM libstdc++ hooks). | ARM firmware under QEMU: values observed through std APIs follow a controlled Chronos clock (advance and discipline), not host or semihosting time. |
| CHR-CMP-002 | Optional POSIX clocks/timers: clock_gettime, clock_getres, clock_settime, nanosleep, clock_nanosleep, timer_create/settime/gettime/delete, clock adjustment. | Per-function tests against POSIX.1-2024 semantics. |
| CHR-CMP-003 | Sleep/notify use an injected execution environment; task suspension is never faked. | Sleep without an execution provider returns an error. |
| CHR-CMP-004 | `steady_clock` stays monotonic while realtime is stepped or slewed. | QEMU demo steps realtime and checks steady_clock. |
| CHR-CMP-005 | No modification of std headers, no declarations in `std`, no override of host libc in normal Linux applications. | Review + Linux build check that host `time()` is unchanged. |
| CHR-CMP-006 | Runtime clock provider registration has safe lifetime; concurrent provider replacement is not permitted. | Test: replacement while registered returns an error. |
| CHR-CMP-007 | Unsupported runtime functions are documented. | Capability matrix lists them. |
| CHR-CMP-008 | The acceptance demo reports linked size, static memory, stack use and runtime allocation (zero). | Measurement recorded per commit. |

## Deployment profiles (CHR-PRF)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-PRF-001 | Profiles minimal, standalone, networked, precision, full select modules; each module option can be overridden. | `profile-*` presets configure and build; module list printed matches the profile. |
| CHR-PRF-002 | API mode (native, standard, hybrid) is independent of profile; hybrid shares one timekeeping instance. | Hybrid test reads the same instance through native and std APIs. |
| CHR-PRF-003 | Minimal profile links no network protocol, calendar, floating point or platform integration. | Symbol scan of a minimal-profile firmware image. |

## Platforms and simulation (CHR-PLT, CHR-SIM)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-PLT-001 | Adapters and examples for bare metal, Linux/POSIX, FreeRTOS, ThreadX, Zephyr on Cortex-M0/M0+/M4/M4F/M7, Cortex-A9, AArch64, x86-64 as capabilities allow. | Each adapter runs its conformance tests on a real kernel, host port or emulator; compilation alone does not count. |
| CHR-PLT-002 | Kernel timekeeping in a microkernel works without network sync; protocol services run in user space. | Example separating kernel monotonic/deadlines from user-space sync. |
| CHR-SIM-001 | Deterministic virtual time with counter width/wrap, oscillator error, frequency change, temperature drift, read latency, quantisation, IRQ latency and missed IRQs. | Seeded simulation reproduces identical traces. |
| CHR-SIM-002 | Network impairments: delay, jitter, asymmetry, loss, duplication, reordering, faulty servers, reference loss and recovery; multi-node with independently drifting clocks. | Scenario tests with independently computed expectations. |
| CHR-SIM-003 | Leap seconds and long-duration (years of virtual time) scenarios. | Scenario tests. |

## Security and fault tolerance (CHR-SEC)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-SEC-001 | External time is untrusted: bounds/timestamp validation, replay protection, malformed-input rejection. | Fuzz harnesses for every decoder/parser and state machine. |
| CHR-SEC-002 | Maximum adjustment, rate limiting and freshness policies are explicit and enforced. | Tests at each limit. |
| CHR-SEC-003 | Unauthenticated or faulty observations never invalidate monotonic time. | Simulation with hostile references: monotonic unchanged in rate beyond the frequency limit, never steps. |
| CHR-SEC-004 | Trust states are explicit and separate from accuracy, precision and sync status. | `clock_quality` fields; tests that trust is never raised implicitly. |
| CHR-SEC-005 | Resource exhaustion, timeouts and cancellation are handled without unbounded growth; reference replacement and transport-failure recovery are safe. | Stress tests for each. |

## Observability and performance (CHR-OBS)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-OBS-001 | Diagnostics are bounded counters/records; logging is never mandatory. | No logging dependency in library code. |
| CHR-OBS-002 | Measured and reported with methodology, workload, platform and limits: clock read and conversion latency, timer insert/cancel/dispatch latency, jitter, deadline misses, convergence time, residual offset, frequency error, holdover drift, packet throughput, memory, stack, code size. | Performance report generated from benchmark runs pinned to a commit. |
| CHR-OBS-003 | No hard real-time claim from host or emulator measurements. | Report wording review. |

## Developer experience and standards (CHR-DX)

| ID | Requirement | Acceptance criterion |
|---|---|---|
| CHR-DX-001 | Installable CMake package: out-of-tree `find_package(chronos REQUIRED)` with component targets. | `ctest -L package` passes. |
| CHR-DX-002 | CMake presets for host, sanitizer, coverage, fuzz, cross and profile builds; reproducible Nix environment that is optional. | Presets configure; Nix shells provide toolchains; plain CMake works without Nix. |
| CHR-DX-003 | Reproducible specification acquisition with pinned checksums; restricted documents are never committed or redistributed. | `tools/specs/fetch.py --verify` passes on a populated cache; repository contains no fetched documents. |
| CHR-DX-004 | Every standards-derived behaviour is traceable to a specification section (or a named public implementation and revision when the standard is unavailable). | `docs/TRACEABILITY.md` row exists for each such behaviour. |
| CHR-DX-005 | Documentation states only verified capability; capability matrix and limitations are kept current. | `docs/CAPABILITIES.md` status matches tests at each integration. |
| CHR-DX-006 | MIT licence; third-party sources are attributed and no incompatibly licensed code is copied. | Licence review; no GPL-derived text in `src/`. |
