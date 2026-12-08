# Known limitations (P2 and external)

Honest inventory after independent review of archive `e363eae94218` and subsequent local fixes.
Publication remains **not approved**.

## Fixed or mitigated in local/integration (post-review)

| Item | Status |
|---|---|
| `ticks_for` INT64_MIN signed overflow | Fixed (P0) |
| `project` / `accumulate` / `max_observation_interval` near-limit arithmetic | Hardened (P1) |
| Soak binary provenance | Isolated builds + checksums |
| Continuous wall-clock endurance harness | Added; campaigns separate from repeated-stress soak |
| Freestanding core | Qualified via chrono shim + preset |
| NTS-KE application records | Over injected secure stream (TLS still external) |

## Achievable remaining / partial

| Item | Notes |
|---|---|
| `catch_up` zero replay bound | Documented behaviour in timer queue; treat zero as skip-equivalent (existing API). No change required beyond tests already covering overflow/end. |
| Hostile authenticated reference simulation | Still partial (`TRACEABILITY` CHR-SEC-003): panic/fault paths exist; no dedicated “actively hostile authenticated peer” long scenario. |
| UDP attach/detach concurrency | Linux UDP transport contract tests exist; stress of attach/detach under load not a dedicated campaign. |
| Hardware timestamp integration | Synthetic correlator only; no silicon PHC path in this tree. |
| Clock uncertainty / trust semantics | Holdover trust retention fixed earlier; further product policy is integrator-owned. |
| Unsupported clock/timer configs | `init()` / create paths return `invalid_argument` / `no_resources`; expand matrix rows as new configs appear. |

## Genuine external blockers

- Owner approval for push / GitHub CI execution / publish
- TLS stack + certificate bootstrap for production NTS-KE
- Silicon interrupt latency / stack watermarks / overnight board soak
- Physical boards reserved elsewhere (Pi 2B/3B+, STM32, PYNQ) — do not contend
- Optional third-party adversarial audit / IEEE conformance claims (none without evidence)
