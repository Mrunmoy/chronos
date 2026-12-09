# Chronos validation report

Recorded: 2026-12-09 Australia/Sydney (AEDT); refreshed for Charon convenience-script
and release-publication mechanism work.

## Feature freeze basis

Freeze tip `f237c7fb79dd754cf50c7deb89284ff501469412` plus subsequent qualification,
examples, release tooling, and documentation commits on `main`.

## Continuous endurance evidence vs post-0a7bd57 commits

Campaign pin: `0a7bd573a6437d49d6d371571792be8972602e8c` — PASS 28800 s
(`endurance-continuous-0a7bd573a643-20261208T094047Z`).

Commits after the pin do not invalidate the campaign; none change the endurance
binary's timekeeping/discipline semantics used in that run. Post-pin work covers
freestanding / NTS-KE / docs / release / holdover-qual / examples / CI / Charon DX.

Prior repeated-stress soak (`soak-e363eae94218-20261208T001508Z`, 2914/2914) remains
separate PASS evidence. Neither campaign is re-run for DX-only tips.

## Holdover qualification (accelerated)

| Check | Result |
|---|---|
| GTest `holdover_qualification.*` | PASS |
| Standalone `holdover_qualification` | PASS |
| Required transitions | sync then holdover then unsynchronised then sync |
| Uncertainty contract | published max_error bounds true error; growth observed |

## Matrix (preserved at tip `79931a2f0270` / `1f1995b4f222`)

| Check | Result |
|---|---|
| host-debug unit | **819/819 PASS** (+ examples, package, qual, endurance smoke) |
| asan / UBSan unit | **820/820 PASS** (re-qualified on final tip; see store report) |
| tsan unit | Re-qualified on final tip (see store report) |
| clang-debug unit | **819/819 PASS** |
| host-release unit+package | **PASS** |
| freestanding-core | **PASS** |
| aarch64-linux (qemu-user) | **764/764 PASS** (host-only harnesses skipped on cross) |
| arm-qemu-mps2 | **3/3 PASS** |
| `./tools/build.sh` | Present; debug/sanitizers/tsan/examples/release entry points |
| release workflow | `gh release create` after gate (CI path) |
| examples (`-L example`) | **22/22 PASS** |

## Release packaging

- `./tools/release.sh package` prepares local `dist/` artifacts.
- `.github/workflows/release.yml` publishes a GitHub Release with `gh release create`
  when `tools/release.sh gate` succeeds for the exact main-branch commit.

## External / integrator dependencies

TLS for production NTS-KE; silicon latency/stack/soak on the target board; optional
third-party audit. See [`LIMITATIONS.md`](LIMITATIONS.md).
