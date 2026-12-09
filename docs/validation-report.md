# Chronos validation report

Recorded: 2026-12-10 Australia/Sydney (AEDT).

## Tip

Feature-frozen `main` after Charon convenience-script, release publication path,
public-doc cleanup, example-scope accuracy, sanitizer re-qualification, and
attribution metadata hygiene.

See companion archive under `~/chronos-recovery/` for the exact tip SHA and
`.tar.gz.sha256`.

## Continuous endurance evidence (preserved; not re-run)

| Campaign | Result |
|---|---|
| Continuous 8 h (`endurance-continuous-0a7bd573a643-20261208T094047Z`) | PASS 28800 s |
| Repeated-stress 8 h soak (`soak-e363eae94218-20261208T001508Z`) | PASS 2914/2914 |

Post-campaign commits are freestanding / NTS-KE / docs / release / holdover-qual /
examples / CI / Charon DX. They do not change the endurance binary's timekeeping
semantics used in those runs.

## Holdover qualification (accelerated)

| Check | Result |
|---|---|
| GTest `holdover_qualification.*` | PASS |
| Standalone `holdover_qualification` | PASS |
| Required transitions | sync → holdover → unsynchronised → sync |
| Uncertainty contract | published max_error bounds true error; growth observed |

## Final tip matrix (`./tools/build.sh`)

| Check | Result |
|---|---|
| `./tools/build.sh debug` | PASS (853/853 incl. unit/examples/package/qual smoke) |
| `./tools/build.sh sanitizers` (ASan + UBSan) | **820/820 PASS** |
| `./tools/build.sh tsan` | **819/819 PASS** |
| `./tools/build.sh examples` | **22/22 PASS** |
| freestanding-core / aarch64 / arm-qemu-mps2 | Prior matrix PASS (preserved; DX tip) |
| release workflow | `gh release create` after gate |

## Release packaging

- `./tools/release.sh package` prepares local `dist/` artifacts.
- `.github/workflows/release.yml` publishes with `gh release create` when the gate
  succeeds for the exact main-branch commit.

## External / integrator dependencies

TLS for production NTS-KE; silicon latency/stack/soak on the target board; optional
third-party audit. See [`LIMITATIONS.md`](LIMITATIONS.md).
