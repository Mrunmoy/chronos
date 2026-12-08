# Chronos validation report (local RC)

Recorded: 2026-12-09 08:45 Australia/Sydney (AEDT).
Tip: `79931a2f0270bad32b433daf43fb932325abf6f4` (`local/integration`).
Publication: **not approved**. No push / tag / GitHub Release.

## Feature freeze basis

Owner-accepted freeze tip `f237c7fb79dd754cf50c7deb89284ff501469412` plus final
qualification/DX commits listed below.

## Continuous endurance evidence vs post-0a7bd57 commits

Campaign pin: `0a7bd573a6437d49d6d371571792be8972602e8c` — PASS 28800 s
(`/home/mrumoy/chronos-recovery/endurance-continuous-0a7bd573a643-20261208T094047Z`).

Commits after the pin (do **not** invalidate the campaign; none change the endurance
binary's timekeeping/discipline semantics used in that run):

```
fddfbf7 Ignore local dist/ release prep directory
b15c146 Fix validation-report tip SHAs and provenance wording
d17c6fe Document final RC validation matrix and endurance provenance
47ebe2c Skip host-only endurance harnesses on cross builds
ea5046b Remove accidental pycache from release tooling commit
3e1efa1 Add Chronos release gate and CI example/freestanding jobs
23e5d68 Add comprehensive host examples, coverage matrix and Quick Start
43992ec Add accelerated holdover qualification with uncertainty contract
f237c7f Finalize validation-report for tip archive
dc16c21 Align validation-report archive metadata
5c3f783 Refresh validation-report tip and archive sha256
951d736 Add local validation report for post-review tip
672a72b Treat broken yamllint PATH shim as optional in verify_workflows
5431227 Test catch_up max_catch_up=0 skip-equivalent behaviour
6427177 Document platform runtime and local release prep
c2e80d7 Add NTS-KE client over injected secure transport
8b2947d Qualify freestanding core with chrono shim
```

Conclusion: post-`0a7bd57` work is freestanding / NTS-KE / docs / release / holdover-qual /
examples / CI. Holdover qual and examples are additive. Continuous endurance evidence
remains valid. Prior repeated-stress soak
(`/home/mrumoy/chronos-recovery/soak-e363eae94218-20261208T001508Z`, 2914/2914) remains
separate PASS evidence.

## Holdover qualification (accelerated)

| Check | Result |
|---|---|
| GTest `holdover_qualification.*` | PASS |
| Standalone `holdover_qualification` | PASS |
| Required transitions | sync then holdover then unsynchronised then sync |
| Uncertainty contract | published max_error bounds true error; growth observed |
| OUT | `/home/mrumoy/chronos-recovery/holdover-qual-43992ec8c06a/` |

## Final matrix at `79931a2f0270`

| Check | Result |
|---|---|
| host-debug unit | **819/819 PASS** (+ examples 22/22, package 4/4, qual, endurance smoke) |
| asan unit | **820/820 PASS** |
| clang-debug unit | **819/819 PASS** |
| host-release unit+package | **PASS** |
| freestanding-core | **PASS** |
| aarch64-linux (qemu-user) | **764/764 PASS** (host-only harnesses skipped on cross) |
| arm-qemu-mps2 | **3/3 PASS** (cortex_m + portable_clock + std_chrono) |
| verify_workflows | **PASS** |
| release.sh check / next-version | **PASS** / `v0.1.0` |
| examples (`-L example`) | **22/22 PASS** |

Matrix logs: `/home/mrumoy/chronos-recovery/final-matrix-ea5046bf1429/`
(re-validated after cross harness fix on tip `47ebe2c` / `d17c6fe`).

## v0.1.0 local prep (not published)

- `./tools/release.sh package v0.1.0` → `dist/v0.1.0/` and
  `/home/mrumoy/chronos-recovery/release-v0.1.0-local-79931a2f0270/`
- Final source archive:
  `/home/mrumoy/chronos-recovery/chronos-79931a2f0270.tar.gz`
  sha256 recorded in companion `.tar.gz.sha256` / `SHA256SUMS.txt` after archive

## Remaining external blockers

Owner push/publish; TLS for production NTS-KE; silicon; reserved boards; optional
third-party audit.
