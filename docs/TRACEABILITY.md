# Specification traceability

Maps specification sections to requirement IDs (`docs/REQUIREMENTS.md`), the owning module and
the tests that check them. Specification IDs are the `id` fields of `tools/specs/manifest.json`
(exact revisions and checksums live there). Where a standard is not acquired, the source column
names the public implementation and revision the behaviour was derived from, and the behaviour
is unverified against the standard text.

Test references are `<file>: <suite>.<case>`; files live in `src/<module>/tests/`.

Status values: **tested** (requirement checked by the listed tests), **partial** (contract or
part of the requirement in code; remaining part named), **contract** (interface declared, no
behaviour to test yet), **planned** (no code yet).

## Implemented contracts and modules

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| — Chronos contract (ARCHITECTURE.md units/domains) | CHR-ARITH-001, -002, -007 | core | test_time.cpp: time.frequency_offset_scaling; tests/compile_fail/domain_mixing.cpp: compile_fail.* (cross-domain subtract/compare/assign and ticks-as-duration rejected; control compiles) | tested |
| — Chronos contract (exact conversion, rounding) | CHR-ARITH-003, -004 | core | test_arithmetic.cpp: arithmetic.ticks_to_ns_matches_exact_reference, .ns_to_ticks_matches_exact_reference, .zero_rate_is_rejected, .checked_and_saturating, .div_round_all_modes_signed (vectors from tools/refgen/arith_vectors.py) | tested |
| — Chronos contract (multiply-shift scaling) | CHR-ARITH-005 | core | test_arithmetic.cpp: arithmetic.compute_scale_error_bound_property, .compute_scale_rejects_impossible_range | tested |
| — Chronos contract (portable 128-bit) | CHR-ARITH-006 | core | test_u128.cpp: u128.* (4 cases); chronos_core_portable_u128_tests re-runs u128 and arithmetic with CHRONOS_PORTABLE_U128 | tested |
| — Chronos contract (counter wrap) | CHR-ARITH-008 | core | test_arithmetic.cpp: arithmetic.counter_delta_wraps | tested |
| — Chronos contract (seqlock publication) | CHR-TK-006 | core | test_seqlock.cpp: seqlock.single_thread_round_trip, .concurrent_readers_never_observe_torn_state (TSan) | tested |
| linux-docs timers/timekeeping.rst "Clock sources", "Clock events" (behavioural reference) | CHR-CS-001, CHR-CE-001 | clocksource, clockevent | — | contract |
| linux-docs timers/timekeeping.rst "Clock sources" | CHR-CS-002, CHR-CS-004 | clocksource | test_clocksource_info.cpp: clocksource_info.resolution_rounds_up, .max_observation_interval_accounts_for_fast_oscillator | tested |
| — Chronos contract (counter extension) | CHR-CS-005 | clocksource | test_counter_extender.cpp: software_extender.extends_across_many_wraps, .gap_of_a_full_period_is_undetectable | tested |
| — Chronos contract (overflow-assisted extension) | CHR-CS-006 | clocksource | test_counter_extender.cpp: overflow_extender.resolves_pending_overflow_race, .randomised_sequence_with_delayed_isr | tested |
| linux-docs timers/timekeeping.rst; impl-linux kernel/time/timekeeping.c (v7.3, behavioural model only) | CHR-TK-001, CHR-TK-007 | timekeeping | test_timekeeper.cpp: timekeeper.narrow_counter_tracks_exact_time_across_many_wraps, .late_read_beyond_fast_path_is_exact_with_64_bit_counter | tested |
| posix-2024 clock_getres.html (CLOCK_MONOTONIC cannot be set; CLOCK_REALTIME settable); cpp-n4861 [time.clock.steady] | CHR-TK-002 | timekeeping | test_timekeeper.cpp: timekeeper.frequency_adjustment_changes_rate_but_not_raw, .monotonic_never_decreases_under_random_adjustments_and_steps | tested |
| posix-2024 clock_getres.html (realtime settable, independent of monotonic) | CHR-TK-003 | timekeeping | test_timekeeper.cpp: timekeeper.realtime_steps_follow_policy_and_leave_monotonic_alone | tested |
| iers-bulletin-c (TAI−UTC); iana-leap-seconds | CHR-TK-004 | timekeeping | test_timekeeper.cpp: timekeeper.tai_requires_known_offset | partial: offset is caller-supplied; leap table parsing planned (calendar) |
| impl-linux CLOCK_BOOTTIME semantics (behavioural) | CHR-TK-005 | timekeeping | test_timekeeper.cpp: timekeeper.suspend_resume_with_running_counter_advances_boottime_only, .resume_without_sleep_information_marks_boottime_incomplete | tested |
| — Chronos contract (lock-free readers) | CHR-TK-006 | timekeeping | test_timekeeper_concurrency.cpp: timekeeper_concurrency.readers_see_non_decreasing_monotonic_under_writer_churn (TSan) | tested |
| — Chronos contract (quality/trust) | CHR-TK-008, CHR-TK-009, CHR-SEC-004 | core, timekeeping | test_time.cpp: time.quality_defaults_are_untrustworthy; test_timekeeper.cpp: timekeeper.starts_at_zero_with_unknown_utc | tested |
| — Chronos contract (init validation) | CHR-TK-010 | timekeeping | test_timekeeper.cpp: timekeeper.rejects_update_interval_longer_than_counter_period | partial: zero frequency and adjustment-bound rejections untested |
| — Chronos contract (alarm rounding) | CHR-CE-005 | timekeeping | test_timekeeper.cpp: timekeeper.ticks_for_never_fires_early_and_is_tight | tested |
| rfc5905 §7.3 (LI field values 0–3) | CHR-TK-008 | core (`leap_indicator`) | test_time.cpp: time.quality_defaults_are_untrustworthy (default `unknown` only) | partial: encoding values fixed in the enum; NTP mapping planned |
| rfc5905 §7.4 (Kiss-o'-Death DENY/RSTR/RATE) | CHR-NTP-003 | sync (`reference_status::denied`, `rate_limited`) | — | contract |
| — Chronos contract (observations) | CHR-REF-002, CHR-ARITH-009 | sync | test_contracts.cpp: observation.total_error_saturates | partial |
| — Chronos contract (transport honesty, null transport) | CHR-REF-004, CHR-REF-005, CHR-NET-001 | sync | test_contracts.cpp: null_transport.fails_fast_and_never_reports_success, endpoint.ipv4_helper | partial: adapter conformance suite planned |
| — Chronos contract (allocation/exception/RTTI) | CHR-GEN-001 | all | symbol_audit (ctest -L audit) | tested |
| — Chronos contract (package) | CHR-DX-001 | all | package_install, package_consumer_* (ctest -L package) | tested |
| — Chronos contract (spec acquisition) | CHR-DX-003 | tools/specs | `fetch.py --verify`, `--check-metadata` | tested (manual run) |
| — Chronos contract (runtime clocksource frequency change) | CHR-CS-007 | timekeeping | test_timekeeper.cpp: timekeeper.source_frequency_changes_keep_clocks_continuous_and_exact, .source_frequency_change_requires_capability, .source_frequency_change_rejects_rate_that_breaks_update_interval | tested |

## Planned

| Source (section) | Requirement IDs | Owning module |
|---|---|---|
| linux-docs timers/hrtimers.rst, highres.rst, no_hz.rst; impl-freertos, impl-zephyr, minix3-clock (behavioural) | CHR-TMR-001…008 | timers |
| linux-docs timers/highres.rst (clock event programming) | CHR-CE-002, -003, -004 | clockevent adapters, sim |
| rfc5905 §6 (timestamp formats, eras), §7 (packet), §8 (on-wire), §10 (clock filter), §11.2.1 (selection) | CHR-NTP-001…005 | ntp |
| rfc4330, rfc2030, rfc1305 (interop with older peers) | CHR-NTP-004, -009 | ntp |
| rfc7822, rfc9748 (extension fields, registries) | CHR-NTP-001 | ntp |
| rfc8573 (AES-CMAC MAC), rfc8915 (NTS) | CHR-NTP-006 | ntp |
| rfc9769 (interleaved modes) | CHR-NTP-007 | ntp |
| rfc9109 (port randomisation) | CHR-NTP-008 | adapters |
| rfc8633 (BCP 223: polling, no hard-coded servers) | CHR-NET-004, -005 | ntp, sync |
| rfc10030 (NTP over PTP) | CHR-NTP-001 | ntp, ptp |
| rfc7384 (time protocol threats) | CHR-SEC-001…005 | sync, ntp, ptp, discipline |
| ieee-1588-2019 via impl-linuxptp v4.4 and linux-docs driver-api/ptp.rst (unverified against the standard) | CHR-PTP-001…004 | ptp |
| ieee-802.1as-2020 via impl-linuxptp v4.4 gPTP configuration (unverified) | CHR-PTP-004 | ptp |
| linux-docs networking/timestamping.rst | CHR-REF-007, CHR-PTP-003 | sync, adapters |
| rfc2783, linux-docs driver-api/pps.rst, gpsd-docs time service HOWTO | CHR-GNSS-001, -002 | gnss |
| is-gps-200 §20.3.3.5.2.4 (UTC), week number | CHR-GNSS-004 | gnss |
| nmea-0183 via gpsd-docs NMEA.adoc release-3.28 (unverified) | CHR-GNSS-003 | gnss |
| rfc3339 §5.6, rfc9557 §2.2 and §3 | CHR-CAL-002 | calendar |
| posix-2024 XBD 4.19 (Seconds Since the Epoch) | CHR-CAL-001, -004 | calendar |
| iana-leap-seconds, iers-bulletin-c, itu-r-tf460-6 | CHR-CAL-003, CHR-SIM-003 | calendar, sim |
| rfc5905 §6 (era 1 starts 2036-02-07) | CHR-CAL-005 | calendar, ntp |
| posix-2024 clock_getres/clock_nanosleep/nanosleep/timer_*/time pages; posix-2017-gettimeofday | CHR-CMP-001, -002, -003 | compat |
| cpp-n4861 / cpp-working-draft [time.clock] | CHR-CMP-001, -004 | compat |
| c-n2310 §7.27, c-n3220 §7.29 (`<time.h>`) | CHR-CMP-001 | compat |
| arm-ddi0487 (Generic Timer), arm-ddi0403 / arm-ddi0553 (SysTick) | CHR-PLT-001 | adapters |
| minix3-clock (kernel clock vs user-space time service) | CHR-PLT-002 | adapters, timers |
| — Chronos contract (discipline) | CHR-DSC-001…008 | discipline |
| — Chronos contract (simulation) | CHR-SIM-001…003 | sim |
