#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Local verification of in-tree GitHub workflow drafts. Does not contact GitHub,
# does not publish releases, and does not push. Run from any directory.
#
# Usage: tools/ci/verify_workflows.sh
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

fail=0
workflows=(.github/workflows/ci.yml .github/workflows/extended.yml .github/workflows/nix.yml
           .github/workflows/release.yml)

echo "== workflow files =="
for w in "${workflows[@]}"; do
    if [[ ! -f "$w" ]]; then
        echo "MISSING $w" >&2
        fail=1
    else
        echo "OK $w"
    fi
done

echo "== yamllint (if available) =="
if command -v yamllint >/dev/null 2>&1; then
    set +e
    yamllint_out=$(yamllint -d '{extends: relaxed, rules: {line-length: disable, truthy: disable}}' \
        "${workflows[@]}" 2>&1)
    yamllint_rc=$?
    set -e
    if [[ $yamllint_rc -eq 0 ]]; then
        echo "yamllint: PASS"
    elif echo "$yamllint_out" | grep -q 'ModuleNotFoundError\|No module named'; then
        echo "yamllint shim broken on PATH; skipped (optional)"
        echo "$yamllint_out" | tail -n 3
    else
        echo "$yamllint_out" >&2
        echo "yamllint: FAIL" >&2
        fail=1
    fi
else
    echo "yamllint not installed; skipped"
fi

echo "== actionlint (if available) =="
if command -v actionlint >/dev/null 2>&1; then
    if actionlint "${workflows[@]}"; then
        echo "actionlint: PASS"
    else
        echo "actionlint: FAIL" >&2
        fail=1
    fi
else
    echo "actionlint not installed; skipped (optional)"
fi

echo "== ci.yml presets must exist in CMakePresets.json =="
python3 - <<'PY' || fail=1
import json
import re
import sys
from pathlib import Path

ci = Path(".github/workflows/ci.yml").read_text()
# Walk into strategy.matrix.preset (not the job id "preset:").
presets = []
in_matrix = False
in_preset_list = False
for line in ci.splitlines():
    if re.match(r"\s+matrix:\s*$", line):
        in_matrix = True
        in_preset_list = False
        continue
    if in_matrix and re.match(r"\s+preset:\s*$", line):
        in_preset_list = True
        continue
    if in_preset_list:
        m = re.match(r"\s+-\s+([A-Za-z0-9_-]+)\s*$", line)
        if m:
            presets.append(m.group(1))
            continue
        if line.strip() == "" or line.strip().startswith("#"):
            continue
        break

names = {p["name"] for p in json.loads(Path("CMakePresets.json").read_text()).get(
    "configurePresets", [])}
missing = [p for p in presets if p not in names]
if not presets:
    print("FAIL: no presets parsed from ci.yml matrix", file=sys.stderr)
    sys.exit(1)
for p in presets:
    print(("OK" if p in names else "FAIL"), "preset", p)
if missing:
    print("missing from CMakePresets.json:", ", ".join(missing), file=sys.stderr)
    sys.exit(1)
print(f"parsed {len(presets)} ci matrix presets")
PY

echo "== local reproduction (no remote) =="
cat <<'EOF'
# Reproduce the CI gate locally (owner machine / nix develop):
#   tools/ci/run_preset.sh host-debug
#   tools/ci/run_preset.sh arm-qemu-vexpress-a9
#   tools/ci/fuzz_smoke.sh 60
# Package smoke:   ctest --test-dir build/host-debug -L package --output-on-failure
# Source archive:  tools/ci/make_source_archive.sh ~/chronos-recovery
# Draft plan:      docs/design/release-packaging-plan.md
# Do NOT push, create GitHub Releases, or merge to main without owner approval.
EOF

if [[ $fail -ne 0 ]]; then
    echo "verify_workflows: FAIL" >&2
    exit 1
fi
echo "verify_workflows: PASS"
