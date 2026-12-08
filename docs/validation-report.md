# Chronos validation report (local RC)

Recorded: 2026-12-09 08:45 Australia/Sydney (AEDT).
Tip:  ().
Publication: **not approved**. No push / tag / GitHub Release.

## Feature freeze basis

Owner-accepted freeze tip  plus final qualification/DX commits below.

## Continuous endurance evidence vs post- commits

Campaign pin:  — PASS 28800 s
().

Commits after the pin (does **not** invalidate the campaign; none change the endurance
binary's timekeeping/discipline semantics used in that run):



Conclusion: post- work is freestanding/NTS-KE/docs/release/holdover-qual/examples/CI.
Holdover qual and examples are additive. Continuous endurance evidence remains valid.
Prior repeated-stress soak (, 2914/2914) remains separate PASS evidence.

## Holdover qualification (accelerated)

| Check | Result |
|---|---|
| GTest  | PASS |
| Standalone  | PASS |
| Required transitions | sync → holdover → unsynchronised → sync |
| Uncertainty contract | published max_error bounds true error; growth observed |
| OUT |  |

## Final matrix @ 

| Check | Result |
|---|---|
| host-debug unit | **819/819 PASS** (+ examples 22/22, package 4/4, qual, endurance smoke) |
| asan unit | **820/820 PASS** |
| clang-debug unit | **819/819 PASS** |
| host-release unit+package | **PASS** |
| freestanding-core | **PASS** |
| aarch64-linux (qemu-user) | **764/764 PASS** (after host-only harness skip) |
| arm-qemu-mps2 | **3/3 PASS** (cortex_m + portable_clock + std_chrono) |
| verify_workflows | **PASS** |
| release.sh check / next-version | **PASS** /  |
| examples () | **22/22 PASS** |

Matrix logs:  (tip moved to  for cross fix).

## v0.1.0 local prep (not published)

-  via created_utc=20261208T214226Z
treeish=HEAD
commit=47ebe2c864986f37303f846806c23e4534c20817
short=47ebe2c86498
branch=local/integration
archive=/home/mrumoy/sandbox/cpp/chronos-integration/dist/v0.1.0/chronos-47ebe2c86498.tar.gz
sha256_file=/home/mrumoy/sandbox/cpp/chronos-integration/dist/v0.1.0/chronos-47ebe2c86498.tar.gz.sha256
sha256=d156846d889f9af431ba7238e4dee4f7900569541738a27bd555f02f184ae594
bytes=4242279
note=local recovery archive only; not a published release
make_source_archive: wrote /home/mrumoy/sandbox/cpp/chronos-integration/dist/v0.1.0/chronos-47ebe2c86498.tar.gz
[release] Wrote /home/mrumoy/sandbox/cpp/chronos-integration/dist/v0.1.0/RELEASE_NOTES.md (no tag, no GitHub Release).
tag=v0.1.0
commit=47ebe2c864986f37303f846806c23e4534c20817
publish=forbidden_unless_CHRONOS_RELEASE_PUBLISH
[release] local package at /home/mrumoy/sandbox/cpp/chronos-integration/dist/v0.1.0 (not published)
- Recovery archive of final tip: see 

## Remaining external blockers

Owner push/publish; TLS for production NTS-KE; silicon; reserved boards; optional third-party audit.
