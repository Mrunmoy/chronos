# Chronos mission specification (owner-supplied, 29 sections) — working copy, not product docs

Note: section 1/3 paths are the owner's desktop paths; GitHub repo is Mrunmoy/chronos.
Owner decisions since: paywalled standards (IEEE 1588/802.1AS/NMEA) will NOT be purchased —
derive from trusted public implementations (Linux, BSDs/Unix, Apple OSS, linuxptp, chrony, NTPsec),
as done in Charon and Iris. Cloud dev branch: main-k22pmc (pushing there preserves work; no merge to
main, no releases without approval).

## 1. Mission
Production-quality, independently usable C++20 timekeeping, timing and clock synchronisation library
for embedded systems, RTOSes, application processors and distributed systems. Capabilities of a
mature Unix-like timekeeping subsystem without requiring Unix. Comprehensive implementation, not a roadmap.

## 2. Fundamental requirements
C++20; SOLID; TDD; dependency injection; explicit ownership/lifetime; freestanding-compatible core;
zero dynamic allocation in core; no exceptions/RTTI in core; caller-owned memory; bounded resources;
event-driven; deterministic where achievable; independent component usability; spec-driven; explicit
errors; minimal abstractions; no mandatory OS dependency; no mandatory ecosystem-library dependency.
Use std C++20 where it fits; don't reimplement std. No speculative abstractions, redundant docs,
obvious comments, or repo text repeating development instructions.

## 3. Ecosystem boundaries (read-only references)
Elysium (RTOS, ms-os), Charon (network stack), Iris (USB stack), Hephaestus (HW timers/peripherals),
Atlas (storage; optional calibration persistence). Also Aether, Vortex (event execution), Ouroboros.
Locate real interfaces, don't assume. Never modify/build in/reset their repos.
Ownership: Hephaestus=hw timer mechanisms; Chronos=portable timekeeping/sync; Charon=networking;
Vortex=event execution; Elysium=kernel scheduling/interrupt/policy; Atlas=optional storage.
Chronos usable without all of them.

## 4. Multi-agent execution
Principal architect + integration coordinator; parallel subagents; isolated worktrees.
A Standards acquisition & contracts | B Core arithmetic, clocksources, timekeeping |
C Software timers, deadlines, tickless | D Calibration, discipline, holdover |
E NTP/SNTP, optional network sync | F PTP, precision timing, GNSS/PPS |
G Std C, C++20, POSIX compat | H Platform adapters, deterministic simulation |
I Validation, interop, performance, infrastructure.
Parallel ownership, not gates. Architect owns shared interfaces; no incompatible time types/clock
interfaces/transports/execution mechanisms. Report honestly if no real parallelism.

## 5. Standards acquisition
Before each standards-dependent component, acquire/study specs. Reproducible acquisition tooling +
reference manifest.
Internet time: RFC 5905 + updates/errata/successors; RFC 8633; RFC 8915; NTP extension fields; NTP
auth; NTP client port randomisation; NTP interleaved mode; NTP-over-PTP; historical NTP/SNTP for
interop; RFC 3339; RFC 9557; other normative refs.
Precision: IEEE 1588; IEEE 802.1AS; amendments/corrigenda/profiles; HW timestamping docs; GNSS timing
& PPS; IS-GPS-200 revisions.
System: POSIX/IEEE 1003.1 clocks & timers; C time interfaces; C++20 std::chrono; ISO 8601; ITU-R UTC
& time-signal recs; IERS leap-second pubs; Linux timekeeping/clocksource/clockevent/hrtimer docs;
MINIX clock task/timers/system service; ARM architectural timer docs; MCU reference manuals/errata.
Implementations: Linux, MINIX, chrony, ntpd, NTPsec, linuxptp, FreeRTOS/ThreadX/Zephyr timing.
No blind copying; no incompatible licensing.
Per spec record: source, exact revision, acquisition status, checksum, normative refs,
errata/supersession, modules, conformance tests, limitations.
Download legal ones; record blockers precisely; never bypass, invent normative behaviour, or claim
unsupported conformance; respect redistribution restrictions.

## 6. Core architecture
Independently selectable modules, one-way deps, suggested: core, clocksource, clockevent,
timekeeping, timers, discipline, sync, ntp, ptp, gnss, calendar, compat, sim, adapters (refine when
justified). No cycles. Minimal deployment links no network protocols, calendar, floating point or
platform integrations unless selected.

## 7. Time representation & arithmetic
std::chrono duration/time_point where appropriate. Ticks; ns/us/ms/s; signed differences; absolute
deadlines; domain-specific timestamps; fixed-point frequency correction; overflow-safe arithmetic;
checked conversions; configurable rounding; counter wrap; long-duration stability; explicit
uncertainty; domain conversion. Prevent cross-domain arithmetic. Multiply-and-shift conversion.
Portable for no-FPU; don't assume native 128-bit. Validate against independent high-precision refs.

## 8. Clocksource abstraction
Separate counter reading (clocksource: what time is it) from alarms (clockevent: notify later), Linux
style. Characteristics: width, frequency, direction, resolution, wrap, read latency, stability,
suspend behaviour, frequency changes, HW timestamp capture. Safe narrow-counter extension with explicit
max observation interval; overflow-interrupt-assisted extension; never claim recovery of arbitrary
missed wraps. Concurrent timestamping & safe state publication; 32-bit non-atomic 64-bit access;
optional injected sync for bare metal/RTOS/SMP.

## 9. System clocks
Raw monotonic; disciplined monotonic; realtime; boottime; TAI; virtual; external reference domains.
Preserve semantics; wall corrections never move monotonic backwards; realtime adjusted by explicit
policy; boottime claims suspend-inclusive only with platform info. Track validity & quality: states
uninitialised, unsynchronised, acquiring, synchronised, holdover, degraded, faulted. Unknown UTC is
distinct from valid monotonic; never present arbitrary startup time as trustworthy UTC.

## 10. Software timers & deadlines
Independent bounded component: one-shot, periodic, absolute & relative deadlines, cancel, reschedule,
generation-safe handles, configurable capacity, efficient next-deadline, tickless, missed-deadline
reporting, periodic skip/catch-up policies, jitter measurement, expiration statistics.
Evaluate bounded heaps/ordered queues/timing wheels; pick by measurement. Separate expiration from
callback execution; event publication / notification / caller-driven dispatch; no blocking callbacks
from ISR. Not a scheduler, don't duplicate Vortex; expose next-deadline + process-expired. Precise
cancellation & callback lifetime semantics. Test concurrent cancel/expire, handle reuse, reentrancy.

## 11. Calibration & discipline
Offset, frequency, drift estimation; fixed-point freq adjust; slew limits; initial step; controlled
later corrections; holdover; reference freshness; uncertainty propagation; outlier rejection;
reference quality & selection; optional temperature compensation; persistent calibration
import/export. Authoritative refs + independent numerical models. Allocation-free; floating point
optional. No unstable loops/excess freq adjust/overflow. Monotonic non-decreasing during discipline.
Explicit policy for realtime steps, backward adjustment, large initial offsets. Validate convergence,
stability, holdover under: freq error, temperature drift, reference loss, noise, asymmetric delay,
sudden reference change, long duration. No accuracy claims beyond measured uncertainty.

## 12. Pluggable references & transport
All references optional; injectable: HW RTC, network time servers, PTP, GNSS/PPS, external sync
pulses, manual set, persistent calibration, virtual sources, custom radio/UART transports.
Pluggable network transport; no required Charon/lwIP/sockets. Capabilities: availability
notification, endpoint addressing, send, receive, async completion, SW timestamps, HW timestamps,
buffer ownership, cancellation, failure reporting. Null/unavailable transport: local time & timers
continue; net sync disabled/suspended; no unbounded queue; no needless polling; failures reported
honestly; never report discarded as sent. Explicit attach/detach lifetime & concurrency; no callbacks
into destroyed/detached transports.

## 13. Network sync lifecycle
Policies: disabled; on connectivity; periodic; adaptive polling; on-demand; continuous precision;
holdover after loss. Lifecycle: 1 monotonic at boot; 2 realtime from RTC/persistent; 3 UTC
unsynchronised without trusted ref; 4 networking init on monotonic; 5 begin sync when transport up;
6 estimate offset/freq/uncertainty; 7 discipline; 8 continue on disconnect; 9 holdover; 10 resume on
reconnect. No circular init deps; bounded retry, configurable backoff, protocol-appropriate polling;
configurable servers; no hardcoded public servers.

## 14. NTP & SNTP
Inspect Charon SNTP read-only; don't duplicate. Consume observations from existing protocol impls.
Native NTP/SNTP independent of transport. Packet encode/decode; client req/resp; server; four
timestamps; offset/delay; era handling; fixed-point timestamps; refid; stratum; root delay &
dispersion; leap indicators; polling; reachability; multiple sources; selection; invalid-response
rejection; replay/originate validation; KoD; rate limiting; authentication where supported.
Full NTP filter/select/discipline separate from minimal SNTP; no full-conformance claim from SNTP.
Optional crypto interfaces for auth & NTS; no own TLS/crypto lib. Address initial trusted-time
problem for certificate validation. Interop vs independent NTP impls in local controlled envs.
No excessive public server traffic.

## 15. PTP
Optional transport-independent PTP per legitimately acquired IEEE specs; clearly documented initial
standards/profile scope. Message encode/decode; ordinary clock; clock identity; Announce; BMCA;
sync state machines; Sync/Follow_Up; one-step & two-step; E2E delay; P2P delay; sequence tracking;
HW timestamp correlation; correction fields; discipline; quality & uncertainty; timeout & recovery.
Investigate grandmaster, boundary, transparent clocks, 802.1AS. Only implement/advertise what specs &
platforms justify. Injected transports: raw Ethernet, UDP/IP, others. No mandatory Charon/Hephaestus.
Validate vs linuxptp in simulated/virtual networks. Distinguish SW vs HW timestamp validation.

## 16. GNSS, PPS, external sync
PPS capture; pulse↔absolute-time correlation; configurable polarity & characteristics; missing-pulse
detection; sequence validation; frequency estimation; holdover; external uncertainty; domain
conversion. HW capture outside portable core; GNSS transport/drivers optional; standard message
interfaces without full GNSS stack. Test wrong pulse-to-second association, missing pulses, delayed
metadata, reference loss.

## 17. Calendar, UTC, TAI
Allocation-free: Unix epoch; Gregorian; UTC↔TAI; leap years; leap-second info; ISO 8601 & RFC 3339
parse/format; explicit offsets; pre/post-epoch dates; Y2038 safety; NTP era rollover. Distinguish
POSIX time, UTC, TAI. Define behaviour when leap data unavailable/stale. Caller-provided leap data,
reproducible updates. No full tz database in minimal; optional tz only if justified. Reuse std
calendar where adequate.

## 18. Std C, C++20, POSIX compatibility (fundamental)
Optional runtime integration so ACTUAL std C/C++ time functions get time from Chronos on embedded
toolchains — not look-alike functions. Hooks for Newlib, Picolibc, ARM libstdc++, others.
Functions: time(), gettimeofday(), std::time(), steady_clock::now(), system_clock::now(). Reuse std
calendar/formatting. Optional POSIX: clock_gettime, clock_getres, clock_settime, nanosleep,
clock_nanosleep, timer_create, timer_settime, timer_gettime, timer_delete, clock adjustment.
Sleep/notify use injected execution environment; never fake task suspension. Investigate
this_thread::sleep_for/sleep_until. Document unsupported runtime functionality. Don't modify std
headers or declare into std. Don't override host libc in normal Linux apps. Safe runtime clock
registration & lifetime; no unsafe concurrent provider replacement.

## 19. Std-library acceptance demo
Real embedded ARM app (QEMU initially) using steady_clock::now(), system_clock::now(),
std::time(nullptr), plus POSIX clocks. Verify they come from Chronos; advance/discipline a controlled
Chronos clock and observe via std APIs; ensure not host time / semihosting clock / separate runtime
timer; monotonic during realtime adjustment. Measure linked size, static memory, stack, runtime
allocation. Cross-compile + exported symbols alone insufficient. Shared example portable between
native Unix and embedded Chronos.

## 20. Deployment profiles
CMake presets: Minimal (clocksource, monotonic, deadlines); Standalone (+RTC, timers); Networked
(NTP/SNTP, discipline); Precision (PTP, PPS, HW timestamps); Full. API modes: Native, Standard,
Hybrid — independent dimension. Hybrid shares one timekeeping instance; no duplicate clock state.
Options must genuinely select functionality. Allocation-free core in all profiles.

## 21. Platform integrations
Adapters + consumer examples: bare metal, Linux/POSIX, FreeRTOS, ThreadX, Zephyr, Cortex-M0/M0+,
M4/M4F, M7, Cortex-A9, AArch64, x86-64. Investigate RP2040, ESP32. Single & multicore per
capabilities. Cortex-M: HW counters, interrupts, RTOS. Cortex-A microkernel: separate kernel
monotonic, kernel deadlines, user-space sync policy, user-space protocol services, app timers. Kernel
timekeeping needs no network sync. Don't modify Elysium. Validate with real kernels/host ports/
emulation; headers + compilation insufficient.

## 22. Deterministic simulation
Counter widths, wrap, oscillator error, freq changes, temperature drift, read latency, quantisation,
IRQ latency, missed IRQs, net delay, jitter, asymmetry, loss, duplication, reordering, reference
loss/recovery, faulty servers, leap seconds, long duration. Deterministic virtual time. Multi-node
with independently drifting clocks. Reproducible seeds, independently computed expectations.
Distinguish accelerated simulation from wall-clock endurance.

## 23. Security & fault tolerance
External time untrusted: bounds validation, timestamp validation, replay protection, auth interfaces,
rate limiting, outlier rejection, max adjustment policy, freshness, explicit trust states, malformed
rejection, resource exhaustion handling, timeout/cancel, safe reference replacement, recovery after
transport failure. Review incorrect-time consequences for TLS, logging, scheduling, distributed
acquisition. Never let unauthenticated/faulty observations invalidate monotonic. Distinguish
accuracy, precision, sync status, trust.

## 24. Observability & performance
Bounded diagnostics, no mandatory logging. Measure: clock read latency, conversion latency, timer
insert/cancel latency, dispatch latency, max jitter, deadline misses, convergence time, residual
offset, freq estimation error, holdover drift, reference uncertainty, packet throughput, memory,
stack, code footprint, instance memory. Benchmark integer/fixed-point on targets; compare with
independent impls; report methodology/workload/platform/limits. No hard-RT claims from host/emulation.

## 25. Validation & quality
GCC & Clang; debug & optimised; ASan; UBSan; TSan; coverage-guided fuzzing; property-based arithmetic
tests; independent numerical models; ARM cross; AArch64; QEMU; Renode where appropriate; actual
std-library runtime execution; protocol interop; deterministic concurrency tests; priority-based RTOS
tests; zero-allocation verification; exception & RTTI verification; instantiated-template allocation
verification; security review; independent adversarial reviews; spec traceability.
Fuzz: NTP packets, PTP packets, calendar/timestamp parsers, clock conversion inputs, protocol state
machines, reference-management transitions. Exercise production code, not just mocks. Reproduce
defects before fixing.

## 26. Extended reliability
Millions of timer ops; repeated rollover; long discipline; repeated attach/detach; multiple reference
failures/recoveries; concurrent reads & adjustments; multi-node; timer exhaustion & recovery;
cancellation races; long holdover; malformed traffic; runtime provider lifecycle. Run meaningful
stress; long real-time endurance where practical in parallel. Short regression ≠ overnight soak. Pin
each run to commit & config; keep seeds, measurements, failure evidence. Don't use boards/probes
occupied by other agents.

## 27. Developer experience
Concise API docs; standalone examples; CMake targets w/ component selection; presets; reproducible
Nix env; installable CMake package; out-of-tree find_package(chronos REQUIRED); CI; spec acquisition
tooling; spec traceability; capability matrix; performance report; known limitations; security
review; release packaging; licensing & third-party attribution. Charon & Iris as quality refs. No
doc bloat; document verified capability only.

## 28. Integration governance
Contracts before extension: clock identity/domain separation, units, precision/rounding, rollover,
state publication, sync/concurrency, ISR safety, transport ownership, timestamp correlation, runtime
provider lifetime, timer cancellation, callback execution, reference uncertainty, error propagation,
allocation guarantees. Architect coordinates; integrate validated components incrementally; don't
destabilise core with incomplete protocols; optional targets, explicit feature selection.

## 29. Execution & completion
Implement right after essential contracts; continue autonomously; milestones aren't gates. Don't stop
after architecture doc, spec downloads, branches, API declarations, scaffolding, minimal wrapper, or
first workstream. Implement, test, review, fix, commit. Record blockers and continue elsewhere.
Resolve software dependency blockers. No conformance/completion claims from declarations/docs/
compilation. Concise progress record. Final report: implemented functionality; commits; acquired
specs; validation; interop evidence; numerical accuracy; performance; memory; platforms;
unsupported; blockers. Distinguish implemented/verified/experimental/unsupported/planned.
Don't modify other repos. No push/release/restricted-spec upload without explicit approval (cloud:
owner later authorised commits on main-k22pmc; still no merge to main or releases).
Goal: independent, production-quality timekeeping subsystem giving familiar Unix & std C++ timing to
embedded/distributed systems with deterministic, allocation-free core.
