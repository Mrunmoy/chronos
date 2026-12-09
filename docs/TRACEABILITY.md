# Specification traceability

Maps specification sections to requirement IDs (`docs/REQUIREMENTS.md`), the owning module and
the tests that check them. Specification IDs are the `id` fields of `tools/specs/manifest.json`
(exact revisions and checksums live there). Where a standard was not acquired (IEEE 1588,
IEEE 802.1AS, NMEA 0183, IS-GPS-200), the source column names the public implementation or
document and revision the behaviour was derived from; that behaviour is unverified against the
standard text and no conformance is claimed. Module headers cite the same sources per behaviour.

Test references are `<file>: <suite>.<case>` or `<suite>.*` for a whole suite; files live in
`src/<module>/tests/` unless a path is given. Labels and presets are in `docs/VALIDATION.md`.

Status: **tested** (checked by the listed tests), **partial** (the named part is untested or
missing), **contract** (interface only), **not implemented**.

## Core, clocksource, clockevent, timekeeping

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| — Chronos contract (units, domains) | CHR-ARITH-001, -002, -007 | core | test_time.cpp: time.*; tests/compile_fail/domain_mixing.cpp: compile_fail.* | tested |
| — Chronos contract (exact conversion, rounding, overflow) | CHR-ARITH-003, -004 | core | test_arithmetic.cpp: arithmetic.ticks_to_ns_matches_exact_reference, .ns_to_ticks_matches_exact_reference, .checked_and_saturating, .div_round_all_modes_signed (tools/refgen/arith_vectors.py) | tested |
| — Chronos contract (multiply-shift, portable 128-bit) | CHR-ARITH-005, -006 | core | arithmetic.compute_scale_error_bound_property; test_u128.cpp: u128.* (also with CHRONOS_PORTABLE_U128) | tested |
| — Chronos contract (counter wrap, extension) | CHR-ARITH-008, CHR-CS-005, -006 | core, clocksource | arithmetic.counter_delta_wraps; test_counter_extender.cpp: software_extender.*, overflow_extender.*; src/sim/tests/test_long_run.cpp: long_run.* (stress) | tested |
| — Chronos contract (seqlock publication, lock-free readers) | CHR-TK-006 | core, timekeeping | test_seqlock.cpp: seqlock.*; test_timekeeper_concurrency.cpp: timekeeper_concurrency.* (TSan) | tested |
| linux-docs timers/timekeeping.rst "Clock sources", "Clock events" (behavioural) | CHR-CS-001, -002, -004, CHR-CE-001 | clocksource, clockevent | test_clocksource_info.cpp: clocksource_info.* | tested |
| linux-docs timers/highres.rst (clock event programming) | CHR-CE-002, -003 | sim, adapters | src/sim/tests/test_sim_clockevent.cpp: sim_clockevent.*; src/adapters/cortex_m/tests: compare_fixture.*; src/adapters/linux/tests: timerfd_clockevent.*, timerfd_test.* | tested |
| — Chronos contract (handler removal) | CHR-CE-004 | clockevent, adapters | sim_clockevent.removed_handler_is_never_called, sim_clockevent.handler_removed_during_irq_latency_is_not_called, timerfd_test.removed_handler_is_not_called, timerfd_test.concurrent_handler_removal_never_calls_after_clear_returns, compare_fixture.* | tested (sim latency window + Linux timerfd cross-thread clear) |
| linux-docs timers/timekeeping.rst; impl-linux kernel/time/timekeeping.c (behavioural model only) | CHR-TK-001, -007, CHR-CS-007 | timekeeping | test_timekeeper.cpp: timekeeper.narrow_counter_tracks_exact_time_across_many_wraps, .late_read_beyond_fast_path_is_exact_with_64_bit_counter, .source_frequency_changes_keep_clocks_continuous_and_exact | tested |
| posix-2024 clock_getres (CLOCK_MONOTONIC not settable, CLOCK_REALTIME settable); cpp-n4861 [time.clock.steady] | CHR-TK-002, -003 | timekeeping | timekeeper.monotonic_never_decreases_under_random_adjustments_and_steps, .realtime_steps_follow_policy_and_leave_monotonic_alone; tests/stress: stress_discipline, stress_leap_seconds | tested |
| iers-bulletin-c, iana-leap-seconds (TAI − UTC) | CHR-TK-004 | timekeeping | timekeeper.tai_requires_known_offset; tests/stress: stress_leap_seconds | tested |
| impl-linux CLOCK_BOOTTIME semantics (behavioural) | CHR-TK-005 | timekeeping | timekeeper.suspend_resume_with_running_counter_advances_boottime_only, .resume_without_sleep_information_marks_boottime_incomplete | tested |
| — Chronos contract (quality, trust, unknown UTC) | CHR-TK-008, -009, CHR-SEC-004 | core, timekeeping, discipline | time.quality_defaults_are_untrustworthy; timekeeper.starts_at_zero_with_unknown_utc; test_discipline.cpp: discipline.never_upgrades_trust_beyond_the_reference_limit, .holdover_retains_last_trust_until_expiry; docs/SECURITY.md (state vs trust) | tested |
| — Chronos contract (init validation) | CHR-TK-010 | timekeeping | timekeeper.rejects_update_interval_longer_than_counter_period, .rejects_zero_frequency_and_oversize_adjustment_bound; set_frequency out_of_range; set_source_frequency(0) | tested |
| — Chronos contract (alarm rounding) | CHR-CE-005 | timekeeping | timekeeper.ticks_for_never_fires_early_and_is_tight | tested |

## Timers

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| posix-2024 timer_settime, clock_settime (relative timers unaffected by clock_settime); impl-linux v6.12 hrtimer.c, posix-timers.c (overrun) | CHR-TMR-001, -005 | timers | test_timer_queue.cpp: timer_queue_test.* (periodic policies, realtime steps) | tested |
| — Chronos contract (generation-safe handles, capacity) | CHR-TMR-002, -003, CHR-GEN-003 | timers | timer_queue_test.destroyed_handle_is_stale_and_never_touches_reused_slot, .exhaustion_and_recovery; test_timer_model.cpp: timer_model.* | tested |
| linux-docs timers/no_hz.rst, highres.rst (tickless operation, behavioural) | CHR-TMR-004 | timers, timers_tickless | timers/tickless/tests/test_tickless.cpp: tickless_programmer.*, tickless_service.*, tickless_wakeup.*; tests/stress: stress_timers | tested |
| — Chronos contract (cancellation, callback lifetime) | CHR-TMR-006 | timers | test_timer_concurrency.cpp: timer_concurrency.* (TSan); tests/stress: stress_timers | tested |
| — Chronos contract (statistics) | CHR-TMR-007 | timers | timer_queue_test.lateness_statistics | tested |
| — Chronos contract (structure chosen by measurement) | CHR-TMR-008 | timers | src/timers/bench, bench/bench_timer_ops.cpp (`tools/ci/run_benchmarks.sh`) | tested (host only) |

## Calendar, UTC, TAI

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| posix-2024 XBD 4.19 (Seconds Since the Epoch) | CHR-CAL-001, -004 | calendar | test_civil.cpp: civil.* (tools/refgen/calendar_vectors.py) | tested |
| rfc3339 §5.6, §5.7, §5.8; rfc9557 §2.2, §3; iso-8601-1-2019 subset | CHR-CAL-002 | calendar | test_rfc3339.cpp: rfc3339.*; test_ixdtf_iso8601.cpp: ixdtf_fixture.*, iso8601.*; fuzz/calendar | tested |
| iana-leap-seconds (file format, SHA-1 hash line), iers-bulletin-c, itu-r-tf460-6 | CHR-CAL-003 | calendar | test_leap_table.cpp: leap_table.*; test_leap_file.cpp: leap_file.*, sha1.fips_180_examples; calendar_default_leap_table_reproducible | tested |
| rfc5905 §6 (era 1 starts 2036-02-07) | CHR-CAL-005 | calendar, ntp | test_instant.cpp: instant.ntp_eras; test_timestamp.cpp: ntp_timestamp.handles_the_2036_rollover | tested |
| — Chronos contract (no tz database in minimal builds) | CHR-CAL-006 | calendar | tools/audit/check_no_tzdb.py (ctest `calendar_no_tzdb`) | tested (source + calendar archive scan) |

## Synchronisation, discipline, RTC

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| — Chronos contract (observations, transport) | CHR-REF-002, -004, -005, CHR-ARITH-009, CHR-NET-001 | sync, sim, adapters | test_contracts.cpp: observation.*, null_transport.*, endpoint.*; transport contract suite (src/sim/tests/include/chronos/sim/testing/transport_contract.hpp) run as sim_and_null/datagram_transport_contract.* and linux_udp/datagram_transport_contract.* | tested |
| — Chronos contract (observer detach) | CHR-REF-006 | sync, adapters | datagram_transport_contract.no_callbacks_after_detach, .observer_may_be_destroyed_after_detach | partial: no TSan attach/detach race on the UDP transport |
| rfc5905 §11.3, A.5.5 (behavioural: step threshold, panic, stepout, PHI); chrony makestep (behavioural) | CHR-DSC-001, -002, -005 | discipline | test_discipline.cpp: discipline.*; test_servo.cpp: servo.*, slewer.* (tools/refgen/discipline_servo_model.py); test_scenarios.cpp: scenario.* | tested |
| — Chronos contract (holdover, honest error bounds) | CHR-DSC-003, -008 | discipline | discipline.holdover_on_loss_then_unsynchronised_then_resumes_without_step, .holdover_retains_last_trust_until_expiry, .published_stratum_follows_selected_sample_and_holdover; scenario.reference_loss_holdover_drift_stays_within_bound; tests/stress: stress_discipline (max_error checked every simulated second) | tested |
| rfc5905 §11.2.1 (intersection, behavioural); rfc7384 | CHR-DSC-004, CHR-SEC-002 | discipline | test_selection.cpp: intersection.*, outlier_filter.*; discipline.rejects_falseticker_among_three_references, .rejects_malformed_stale_untrusted_and_replayed_observations | tested |
| — Chronos contract (optional float, calibration persistence) | CHR-DSC-006, -007 | discipline, rtc | test_servo_float.cpp: float_servo.* (asan preset); discipline.calibration_round_trip_skips_acquisition; src/rtc/tests: persistent_state.*, store_fixture.* | tested |
| — Chronos contract (RTC seeding stays unsynchronised) | CHR-NET-002 | rtc | test_boot.cpp: boot_fixture.*; test_writeback.cpp: writeback.never_writes_unsynchronised_or_untrusted_time; rtc_integration.boot_sync_writeback_reboot | tested |
| rfc7384 (threats); — Chronos contract (hostile references never move monotonic) | CHR-SEC-001, -003 | discipline, ntp, ptp, gnss | discipline.panic_offset_faults_without_touching_the_clock; fuzz harnesses (VALIDATION.md); tests/stress: stress_discipline (monotonic rate bound) | partial: no simulation with an actively hostile authenticated reference |
| rfc8633 (polling, no hard-coded servers) | CHR-NET-003, -004, -005 | ntp, sync | sntp_fixture.kod_rate_backs_off_with_bounded_poll, .unreachable_after_eight_polls_then_backoff_after_unreach_limit, .transport_loss_and_recovery | partial: connectivity-driven sync policies (CHR-NET-003) are integrator code; no source scan for server names |

## NTP and SNTP

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| rfc5905 §7.3 (Figure 8 header), rfc7822 (extension fields, MAC trailer), rfc9748 (registries) | CHR-NTP-001 | ntp | test_packet.cpp: ntp_packet.*; fuzz/ntp | tested |
| rfc5905 §6 (timestamp formats, eras) | CHR-NTP-002 | ntp | test_timestamp.cpp: ntp_timestamp.* (tools/refgen/ntp_time_vectors.py) | tested |
| rfc5905 §7.4 (Kiss-o'-Death), §8 (on-wire), §9.2, A.5.1 | CHR-NTP-003 | ntp | test_on_wire.cpp: ntp_on_wire.*; test_sntp_client.cpp: sntp_fixture.* (replay, bogus origin, KoD DENY/RSTR/RATE) | tested |
| rfc5905 §14 (SNTP), rfc4330, rfc2030, rfc1305 (older peers) | CHR-NTP-004 | ntp | sntp_fixture.*, sntp_fixture.ntpv3_server_is_accepted | tested |
| rfc5905 §10 (clock filter, erratum 5600), §11.2 (selection with errata 4366 and 6207, cluster, combine), A.5.2, A.5.5 | CHR-NTP-005 | ntp | test_mitigation.cpp: ntp_clock_filter.*, ntp_selection.* (tools/refgen/ntp_mitigation_vectors.py); test_ntp_client.cpp: ntp_fixture.* | tested |
| rfc5905 §9.2 fast_xmit, A.5.3; rfc8633 §5.4, §6.3 (server, rate limiting) | CHR-NTP-005, CHR-SEC-002 | ntp | test_server.cpp: server_fixture.* | tested |
| rfc5905 §7.3 MAC; rfc8573 (AES-CMAC through an injected provider) | CHR-NTP-006 | ntp | ntp_packet.mac_trailers_and_crypto_nak; server_fixture.mac_requests_are_signed_or_nakked; sntp_fixture.mac_authenticated_exchange, .unknown_key_stops_the_association | tested (test MAC provider) |
| rfc8915 §5.3–§5.7 (NTS extension fields, client side) | CHR-NTP-006 | ntp | nts_client.*; nts_sim_peer.*; fuzz/ntp/chronos_fuzz_nts | unit + fuzz + in-process simulated peer; NTS-KE/TLS and server side not implemented |
| rfc9769 (interleaved modes) | CHR-NTP-007 | — | — | not implemented |
| rfc9109 (port randomisation) | CHR-NTP-008 | adapters | src/adapters/linux/tests: udp_transport.randomised_source_ports | tested |
| impl-chrony, impl-ntpsec (local interop) | CHR-NTP-009 | ntp | src/ntp/tests/interop/test_interop.cpp: ntp_interop.*, chronos_server_fixture.*; ntp_interop_ntpd_client_netns (preset integration) | tested |
| rfc10030 (NTP over PTP) | CHR-NTP-001 | — | — | not implemented |

## PTP

Behaviour derived from impl-linuxptp (git 227bbd4715bf, ptp4l 4.0 for captures) and linux-docs
driver-api/ptp.rst; ieee-1588-2019 and ieee-802.1as-2020 were not acquired.

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| linuxptp msg.h, ddt.h; Wireshark packet-ptp.c field offsets (message layout) | CHR-PTP-002 | ptp | test_message.cpp: ptp_message.*, ptp_types.*, ptp_sequence.* (vectors from linuxptp captures, tools/refgen/ptp_golden_vectors.py); fuzz/ptp | tested |
| linuxptp bmc.c (dscmp, dscmp2, bmc_state_decision), fsm.c (ptp_fsm, ptp_slave_fsm) | CHR-PTP-002 | ptp | test_bmca.cpp: ptp_bmca.*, ptp_fsm.* | tested |
| linuxptp port.c (port_synchronize, process_delay_resp, port_peer_delay), tsproc.c | CHR-PTP-002 | ptp | test_delay.cpp: ptp_delay.*, ptp_peer_delay.* (tools/refgen/ptp_delay_vectors.py); test_port.cpp: port_fixture.*; test_port_network.cpp: ptp_network.* | tested |
| impl-linuxptp ptp4l 4.0 (interop over veth, UDP/IPv4, E2E) | CHR-PTP-001, -002 | ptp | src/ptp/tests/interop/test_linuxptp_interop.cpp: ptp_interop.* (preset integration) | tested |
| linux-docs driver-api/ptp.rst, include/uapi/linux/ptp_clock.h (cross-timestamps); networking/timestamping.rst | CHR-PTP-003, CHR-REF-007 | ptp | test_delay.cpp: ptp_correlator.* | partial: synthetic samples only; no hardware timestamping |
| — Chronos decision (feature advertisement) | CHR-PTP-004 | ptp | docs/CAPABILITIES.md PTP section; port.hpp scope statement | tested (review) |
| ieee-802.1as-2020 (gPTP) | CHR-PTP-004 | — | — | not implemented |

## GNSS and PPS

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| rfc2783 (PPS API), linux-docs driver-api/pps.rst, gpsd ppsthread.c (commit 9d47b43822a3), chrony refclock.c (commit 372462ca6c1a), behavioural | CHR-GNSS-001 | gnss | test_pps.cpp: pps.*; fuzz/gnss (fuzz_pps) | tested |
| gpsd ppsthread.c, chrony refclock.c (pulse/message association) | CHR-GNSS-002 | gnss | test_pulse_matcher.cpp: pulse_matcher.*; test_pps_reference.cpp: pps_time_reference.wrong_second_marks_reference_invalid | tested |
| gpsd-docs NMEA.adoc (gpsd commit 9d47b43822a3), gpsd test logs; nmea-0183 not acquired | CHR-GNSS-003 | gnss | test_nmea.cpp: nmea_parse.*, nmea_framer.*, nmea_time.*; fuzz/gnss (fuzz_nmea) | tested |
| gpsd-docs NMEA.adoc "Dates and times"; iana-leap-seconds (TAI − GPS = 19 s); is-gps-200 not acquired | CHR-GNSS-004 | gnss, calendar | test_gps_time.cpp: gps_time.* (tools/refgen/gnss_time_vectors.py); src/calendar/tests: instant.gps_* | tested |

## Standard library and POSIX integration

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| posix-2024 clock_getres/clock_gettime/clock_settime, posix-2017-gettimeofday, c-n3220 §7.29 time() | CHR-CMP-002, -006 | compat | test_posix_clock.cpp: posix_clock.*, posix_clock_ids.*, timekeeper_clock.*; test_registry.cpp: registry.*, registry_slot.*; test_compat_concurrency.cpp: compat_concurrency.* | tested |
| posix-2024 nanosleep, clock_nanosleep | CHR-CMP-002, -003 | compat | test_sleep.cpp: posix_sleep.* | tested |
| posix-2024 timer_create/timer_settime/timer_gettime/timer_getoverrun/timer_delete | CHR-CMP-002 | compat | test_posix_timer.cpp: posix_timer_test.*, posix_timer_unregistered.* | tested (restricted: no signal notification; CLOCK_MONOTONIC and CLOCK_REALTIME only) |
| cpp-n4861 [time.clock.steady], [time.clock.system]; c-n2310 §7.27; newlib/picolibc hooks | CHR-CMP-001, -004, -008 | compat | examples/qemu_std_chrono: qemu_std_chrono, qemu_std_chrono_picolibc (preset arm-qemu-mps2); examples/portable_clock: portable_clock_host, portable_clock_qemu | tested (QEMU) |
| — Chronos contract (no host libc override, hybrid mode) | CHR-CMP-005, CHR-PRF-002 | compat | portable_clock_host (host build links no Chronos); examples/qemu_std_chrono (native + std::chrono::steady_clock / system_clock share one Chronos instance under QEMU) | tested (host: no libc override; QEMU: hybrid sharing in one firmware) |

## Platforms, simulation, general

| Source (section) | Requirement IDs | Module | Tests | Status |
|---|---|---|---|---|
| arm-ddi0403 / arm-ddi0553 (SysTick, Armv6-M/Armv7-M system control) | CHR-PLT-001 | adapters | src/adapters/cortex_m/tests: systick_clocksource.*, systick_overflow_hw.*, compare_fixture.*; examples/cortex_m_qemu: qemu_cortex_m_run_* (QEMU) | tested |
| arm-ddi0487 (Generic Timer, AArch64) | CHR-PLT-001 | adapters | src/adapters/aarch64/tests: generic_timer.* (EL0 counter under qemu-aarch64) | tested |
| impl-freertos (V11 POSIX port), ThreadX public API (tx_api.h) | CHR-PLT-001 | adapters | freertos_posix_*, threadx_linux_* (preset integration) | tested (simulator ports) |
| impl-zephyr; minix3-clock | CHR-PLT-001, -002 | adapters/zephyr | tools/ci/run_zephyr_native_sim.sh | Zephyr adapter verified on native_sim/native/64; MINIX still not implemented |
| arm-ddi0407 (Cortex-A9 MPCore) global/private timer + GIC | CHR-PLT-001 | adapters/cortex_a9, examples/cortex_a_qemu | chronos_adapter_cortex_a9_tests; qemu_cortex_a9_run_vexpress | tested (host logic; QEMU VFP + VBAR IRQ PPI 27 + timekeeper + cpsr_irq_lock) |
| — Chronos trust model (security) | CHR-GEN / security model | docs | docs/SECURITY.md | documented (not a third-party audit) |
| Zephyr native_sim cycle / k_timer / timekeeper | CHR-PLT-001 | adapters/zephyr, examples/zephyr_native_sim | tools/ci/run_zephyr_native_sim.sh (CHRONOS-ZEPHYR PASS) | tested on native_sim/native/64 |
| — Chronos contract (deterministic simulation) | CHR-SIM-001, -002, CHR-GEN-008 | sim | src/sim/tests: engine.*, oscillator.*, sim_clocksource.*, sim_clockevent.*, network.*, scenario.*, determinism.* (tools/refgen/sim_vectors.py); tests/stress: stress_discipline (same-seed trace) | tested |
| iana-leap-seconds; — Chronos contract (long duration) | CHR-SIM-003 | sim | scenario.leap_indicator_reaches_clients; long_run.*; tests/stress: stress_leap_seconds, stress_discipline, stress_timers | tested |
| — Chronos contract (allocation/exception/RTTI) | CHR-GEN-001 | all | symbol_audit (ctest -L audit); bare-metal build-time audit | tested |
| — Chronos contract (bounded diagnostics, measurement) | CHR-OBS-001, -002, -003 | all | bench/, src/*/bench, tools/ci/size_report.py | partial: host timings and archive sizes only; no target latency, stack or jitter measurement |
| — Chronos contract (package, presets, spec acquisition) | CHR-DX-001, -002, -003 | all, tools/specs | package_install, package_consumer_* (ctest -L package); `fetch.py --verify`, `--check-metadata` (manual) | tested |
| — Chronos contract (profiles) | CHR-PRF-001, -003 | build | configure+build presets `profile-minimal` / `standalone` / `networked` / `precision` (local); minimal archives exclude calendar/ntp/ptp/gnss/sim | tested locally (not yet a CI job); bare-metal minimal firmware symbol scan still open |
