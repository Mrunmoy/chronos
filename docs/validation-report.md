# Chronos validation report (local)

Recorded: 2026-12-08 20:53  Australia/Sydney (AEDT).
Tip: `951d736c8e967a7ac35d4a78d85553b4661277e0` (`local/integration`).
Publication: **not approved**. No push.

## Independent-review remediation

| Item | Commit | Evidence |
|---|---|---|
| P0 `ticks_for` INT64_MIN | `beb9510baca716ec5ef963dbc3972307cadf9c2a` | asan + host-debug timekeeping |
| P1 arithmetic | `cd0d6649e374bd83687206452420cca075948f2e` | saturating_add_u64 oracle; observation guards |
| Soak provenance + continuous harness | `23d0e9d` / `0a7bd57` | isolated builds; continuous_endurance |
| Freestanding core | `8b2947d68e704575a604c98e1b2537bbab45a849` | `check_freestanding.sh` PASS |
| NTS-KE injected transport | `c2e80d7214b6ee2e0e0e2924785f4d2825f7437a` | nts_ke unit tests |
| Platform docs + release prep | `64271774e5497b1a047937c451982834f45029fc` | PLATFORM_RUNTIME, prepare_release.sh |
| P2 catch_up zero bound | `543122780fdc3a1904acdd97d6bdd2e6eedbb20a` | typed timer tests |
| verify_workflows yamllint shim | `672a72b9ece0f00fca9abec653f026247c1bdd8e` | optional skip when module missing |

## Final matrix at tip `951d736c8e96`

| Check | Result |
|---|---|
| host-debug `-L unit` | **816/816 PASS** |
| asan subset (P0/P1/NTS-KE) | **5/5 PASS** |
| freestanding-core | **PASS** |
| verify_workflows | **PASS** (yamllint shim skipped) |
| package consumer | **4/4 PASS** |
| Continuous 8h endurance | **running** — `/home/mrumoy/chronos-recovery/endurance-continuous-0a7bd573a643-20261208T094047Z` (not polled; prior repeated-stress 8h PASS preserved) |
| Prior 8h repeated-stress | PASS `soak-e363eae94218-20261208T001508Z` 2914/2914 |
| Prior stress-scale2 | PASS @ f9c4103 |

## Archive

- `/home/mrumoy/chronos-recovery/chronos-951d736c8e96.tar.gz`
- sha256 `b709e87178c0b2d8f8ece988c3b65f5f025f533c4bdb29ea37cc2cb181e141fb`

## Remaining external blockers

Owner push/publish/GitHub CI; TLS for production NTS-KE; silicon; reserved Pi/STM32/PYNQ hardware; optional third-party audit.
