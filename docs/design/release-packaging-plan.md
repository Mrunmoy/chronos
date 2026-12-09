# Release packaging plan

Local readiness for source-archive and GitHub Release packaging.
Remote publication is performed only by `.github/workflows/release.yml` after the
release gate succeeds.

## What a release contains

1. **Source archive** — `git archive` of the release commit (see
   `tools/ci/make_source_archive.sh`). Ship `.tar.gz` + `.sha256` + manifest.
2. **Installable CMake package** — from a clean `host-release` (or profile) build:
   `cmake --install` into a prefix; verified by `./tools/build.sh release`
   (`ctest -L package` / `tools/package_consumer`).
3. **Capability / validation snapshot** — pinned copies of `docs/CAPABILITIES.md`,
   `docs/VALIDATION.md`, `docs/TRACEABILITY.md`, `docs/SECURITY.md` at that tip.
4. **NOTICE / LICENSE / README** — already in-tree; do not invent new licenses at
   pack time.

Optional: host benchmark markdown from `tools/ci/run_benchmarks.sh`;
ARM `size_report.py` tables. Not WCET claims.

## Local preparation checklist

```sh
./tools/build.sh debug
./tools/release.sh package v0.1.0
# Or: tools/ci/prepare_release.sh --out <outdir>
```

## CI publication path

1. `tools/release.sh gate` — requires successful CI for the exact selected main commit.
2. Package artifacts under `dist/`.
3. `gh release create` uploads `chronos-*.tar.gz` and `SHA256SUMS.txt` with notes.
