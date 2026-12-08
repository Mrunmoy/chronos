# Release packaging plan (draft — no publication)

Status: local readiness draft only. **Do not** push tags, create GitHub Releases,
upload artifacts to a public channel, or merge to `main` without owner approval.

Recorded against `local/integration`. Mission §27 / HANDOFF §7.1.

## What a release would contain (when approved)

1. **Source archive** — `git archive` of the release commit (see
   `tools/ci/make_source_archive.sh`). Ship `.tar.gz` + `.sha256` + manifest.
2. **Installable CMake package** — from a clean `host-release` (or profile) build:
   `cmake --install` into a prefix; verified by `ctest -L package`
   (`tools/package_consumer`).
3. **Capability / validation snapshot** — pinned copies of `docs/CAPABILITIES.md`,
   `docs/VALIDATION.md`, `docs/TRACEABILITY.md`, `docs/SECURITY.md` at that tip.
4. **NOTICE / LICENSE / README** — already in-tree; do not invent new licenses at
   pack time.

Optional (owner call): host benchmark markdown from `tools/ci/run_benchmarks.sh`;
ARM `size_report.py` tables. Not WCET claims.

## Local preparation checklist (no remote)

One-shot (preferred):

```sh
tools/ci/prepare_release.sh --out ~/chronos-recovery/release-prep-<tip>
# Artifacts: archive + sha256, docs snapshot, optional install prefix; never publishes
```

Or step-by-step:

```sh
cd /path/to/chronos-integration   # local/integration tip
tools/ci/verify_workflows.sh      # workflow drafts consistent with presets
tools/ci/run_preset.sh host-debug
ctest --test-dir build/host-debug -L package --output-on-failure
tools/ci/make_source_archive.sh ~/chronos-recovery
# Inspect: cat ~/chronos-recovery/chronos-<short>.archive-manifest.txt
```

CI gate reproduction (subset or full matrix) uses `tools/ci/run_preset.sh` per
`.github/workflows/ci.yml`. Extended stress/bench/integration stay manual /
`extended.yml` (workflow_dispatch / weekly) — still not a release.

## Explicitly out of scope until approved

- `git push`, tags, GitHub Releases, crates.io / apt / vcpkg publication
- Signing keys / provenance beyond local sha256
- Merging `local/integration` → `main` or rewriting publish history

## Workflow drafts in-tree

| File | Role | Remote publication? |
|---|---|---|
| `.github/workflows/ci.yml` | push/PR gate via `run_preset.sh` | No (test only) |
| `.github/workflows/extended.yml` | weekly/manual stress, bench, interop | No |
| `.github/workflows/nix.yml` | manual Nix smoke | No |
| `.github/workflows/release.yml` | Gate + artifact prep; publish blocked without `CHRONOS_RELEASE_PUBLISH` | Artifacts only until owner approves |

`tools/ci/verify_workflows.sh` checks the above drafts locally (yamllint /
optional actionlint / preset name sync). It never authenticates to GitHub.
