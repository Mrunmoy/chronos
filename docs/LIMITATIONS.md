# Known limitations

Honest inventory for the feature-frozen release candidate. Publication remains **not approved**.

## Fixed or mitigated in local/integration (post-review)

| Item | Status |
|---|---|
| `ticks_for` INT64_MIN signed overflow | Fixed (P0) |
| `project` / `accumulate` / `max_observation_interval` near-limit arithmetic | Hardened (P1) |
| Soak / continuous endurance provenance | Isolated builds + checksums |
| Continuous wall-clock endurance harness | Added; campaigns separate from repeated-stress soak |
| Freestanding core | Qualified via chrono shim + preset |
| NTS-KE application records | Over injected secure stream (TLS still external) |
| Accelerated holdover qualification | Deterministic sync→loss→growth→expiry→recovery vs uncertainty contract |

## Achievable remaining / partial

| Item | Notes |
|---|---|
| `catch_up` zero replay bound | Documented; treat zero as skip-equivalent. |
| Hostile authenticated reference simulation | Partial (`TRACEABILITY` CHR-SEC-003). |
| UDP attach/detach concurrency under load | Contract tests exist; no dedicated campaign. |
| Hardware timestamp / PHC path | Synthetic correlator only. |
| Clock uncertainty product policy | Holdover retains trust until expiry; further policy is integrator-owned. |

## Genuine external blockers (not invented features)

| Topic | Requirement |
|---|---|
| Publication | Owner approval for push / GitHub CI execution / tags / GitHub Releases |
| TLS / production NTS-KE | Integrator supplies TLS 1.3 (or equivalent) with ALPN `ntske/1`, RFC 5705/TLS 1.3 exporter, and a real AEAD installer. Chronos speaks NTS-KE records only (`nts_ke.hpp`). Toy AEAD in NTP sim tests is not production NTS. |
| Silicon qualification | Interrupt latency, stack watermarks, overnight board soak on target MCU/SoC. Physical boards reserved elsewhere (Pi 2B/3B+, STM32, PYNQ) — do not contend. |
| PTP profiles | BMCA/FSM derived from linuxptp behaviour; no IEEE 1588 profile conformance claim without measured evidence. |
| Freestanding toolchain | Core qualifies with `-ffreestanding` + Chronos chrono shim. Full application still needs a newlib/picolibc (or equivalent) and board bring-up for hosted C library surfaces. |
| Optional audit | Third-party adversarial audit / formal IEEE claims — none without evidence. |

## Campaign evidence (preserved; not re-run)

- Repeated-stress 8 h soak: `soak-e363eae94218-20261208T001508Z` PASS 2914/2914
- Continuous 8 h endurance: `endurance-continuous-0a7bd573a643-20261208T094047Z` PASS 28800 s
