#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Chronos release tooling (Charon/Iris/Hephaestus-style). Local prep by default.
# Does NOT tag, push, or create GitHub Releases unless CHRONOS_RELEASE_PUBLISH=1
# is set in an authorised workflow context (owner approval required).

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "${ROOT_DIR}"

usage() {
    cat <<'EOF'
Usage: ./tools/release.sh <command> [options]

Commands:
  package [VERSION]   Local source archive + notes under dist/ (or --out). No publish.
  next-version        Print next SemVer tag (v0.1.0 until one exists)
  resolve-tag [VER]   Normalize VER, or print next-version
  notes TAG [OUT]     Write release notes for TAG (no tag, no GitHub Release)
  gate                Decide whether a commit may be published. Does not publish
  check               Validate release safeguards and local dist checksums. Does not publish
  runners             Report runner requirements. Does not register runners
  prepare [VERSION]   Alias for tools/ci/prepare_release.sh (local artifacts)
  trigger [VERSION]   Refused unless CHRONOS_RELEASE_PUBLISH=1 (owner-gated)
  -h, --help          Show this help
EOF
}

normalize_tag() {
    local raw="$1"
    [[ "${raw}" == v* ]] || raw="v${raw}"
    if ! [[ "${raw}" =~ ^v[0-9]+\.[0-9]+\.[0-9]+([-.][0-9A-Za-z.]+)?$ ]]; then
        echo "Error: invalid SemVer tag '${raw}'" >&2
        exit 1
    fi
    echo "${raw}"
}

resolve_next_version() {
    local tag latest=""
    while IFS= read -r tag; do
        [[ -n "${tag}" ]] || continue
        if [[ "${tag}" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
            latest="${tag}"
            break
        fi
    done < <(git tag --list 'v[0-9]*.[0-9]*.[0-9]*' --sort=-v:refname || true)
    if [[ -z "${latest}" ]]; then
        echo "v0.1.0"
        return
    fi
    local base="${latest#v}"
    local major minor patch
    IFS='.' read -r major minor patch <<< "${base%%[-+]*}"
    echo "v${major}.${minor}.$((patch + 1))"
}

resolve_tag() {
    if [[ $# -ge 1 && -n "${1:-}" ]]; then
        normalize_tag "$1"
    else
        resolve_next_version
    fi
}

cmd_package() {
    local tag
    tag="$(resolve_tag "${1:-}")"
    local out="${CHRONOS_RELEASE_OUT:-${ROOT_DIR}/dist/${tag}}"
    mkdir -p "${out}"
    tools/ci/make_source_archive.sh "${out}" HEAD
    cmd_notes "${tag}" "${out}/RELEASE_NOTES.md"
    {
        echo "tag=${tag}"
        echo "commit=$(git rev-parse HEAD)"
        echo "publish=forbidden_unless_CHRONOS_RELEASE_PUBLISH"
    } | tee "${out}/manifest.txt"
    ( cd "${out}" && sha256sum chronos-*.tar.gz RELEASE_NOTES.md manifest.txt > SHA256SUMS.txt )
    echo "[release] local package at ${out} (not published)"
}

cmd_notes() {
    local tag
    tag="$(resolve_tag "${1:-}")"
    local out="${2:-dist/RELEASE_NOTES.md}"
    mkdir -p "$(dirname "${out}")"
    {
        echo "# Chronos ${tag}"
        echo
        echo "Proposed initial line starts at v0.1.0. Publication requires owner approval."
        echo
        echo "## Contents"
        echo
        echo "- Source archive \`chronos-<shortsha>.tar.gz\` + \`.sha256\`"
        echo "- Installable CMake package (host-release) verified by \`ctest -L package\`"
        echo "- Capability / validation / limitations snapshot at the release commit"
        echo
        echo "## CI gate"
        echo
        echo "Auto and manual publication require successful CI for the exact selected"
        echo "main-branch commit (see tools/release_gate.py and .github/workflows/release.yml)."
        echo
        echo "Commit: \`$(git rev-parse HEAD)\`"
    } > "${out}"
    echo "[release] Wrote ${out} (no tag, no GitHub Release)."
}

cmd_gate() {
    local event="${CHRONOS_RELEASE_EVENT:-}"
    local sha="${CHRONOS_RELEASE_SHA:-}"
    if [[ -z "${event}" || -z "${sha}" ]]; then
        echo "Error: gate requires CHRONOS_RELEASE_EVENT and CHRONOS_RELEASE_SHA" >&2
        exit 1
    fi
    local pulls_json="${CHRONOS_PULLS_JSON:-}"
    local runs_json="${CHRONOS_CI_RUNS_JSON:-}"
    local tmp_pulls="" tmp_runs=""
    if [[ "${event}" == "workflow_run" && -z "${pulls_json}" ]]; then
        if ! command -v gh >/dev/null 2>&1; then
            echo "Error: gh is required to read merged pull requests" >&2
            exit 1
        fi
        tmp_pulls="$(mktemp)"
        gh api "repos/${GITHUB_REPOSITORY}/commits/${sha}/pulls" > "${tmp_pulls}"
        pulls_json="${tmp_pulls}"
    fi
    if [[ "${event}" == "workflow_dispatch" && -z "${runs_json}" ]]; then
        if ! command -v gh >/dev/null 2>&1; then
            echo "Error: gh is required to read CI runs" >&2
            exit 1
        fi
        tmp_runs="$(mktemp)"
        gh api "repos/${GITHUB_REPOSITORY}/actions/workflows/ci.yml/runs?head_sha=${sha}&event=push&status=success&per_page=20" \
            --jq '.workflow_runs' > "${tmp_runs}"
        runs_json="${tmp_runs}"
    fi
    local decision
    decision="$(python3 "${ROOT_DIR}/tools/release_gate.py" \
        --event "${event}" \
        --sha "${sha}" \
        --ci-conclusion "${CHRONOS_CI_CONCLUSION:-}" \
        --ci-event "${CHRONOS_CI_EVENT:-}" \
        --ci-head-branch "${CHRONOS_CI_HEAD_BRANCH:-}" \
        --ci-repository "${CHRONOS_CI_REPOSITORY:-}" \
        --repository "${GITHUB_REPOSITORY:-}" \
        --pulls-json "${pulls_json}" \
        --runs-json "${runs_json}")"
    printf '%s\n' "${decision}"
    if [[ -n "${GITHUB_OUTPUT:-}" ]]; then
        printf '%s\n' "${decision}" | grep -E '^(should_release|release_sha)=' >> "${GITHUB_OUTPUT}"
    fi
    [[ -n "${tmp_pulls}" ]] && rm -f "${tmp_pulls}"
    [[ -n "${tmp_runs}" ]] && rm -f "${tmp_runs}"
}

cmd_check() {
    echo "=== [release] Local check: no tag and no GitHub Release ==="
    local workflow=".github/workflows/release.yml"
    local gate="tools/release_gate.py"
    [[ -f "${workflow}" && -f "${gate}" ]] || {
        echo "Error: missing release workflow or gate" >&2
        exit 1
    }
    local needle
    for needle in "workflow_run:" "workflow_dispatch:" "should_release" "release.sh gate" "actions: read"; do
        if ! grep -q "${needle}" "${workflow}"; then
            echo "Error: ${workflow} is missing ${needle}" >&2
            exit 1
        fi
    done
    if ! grep -q "merge_commit_sha\|successful CI push on main" "${gate}"; then
        echo "Error: ${gate} does not encode the CI/main gate" >&2
        exit 1
    fi
    local tag
    tag="$(resolve_next_version)"
    if [[ "${tag}" != "v0.1.0" ]] && ! git tag --list 'v[0-9]*' | grep -q .; then
        echo "Error: with no release tags, next version must be v0.1.0 (got ${tag})" >&2
        exit 1
    fi
    # Fixture: dispatch without successful CI must refuse
    local sha="aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    local decision
    decision="$(CHRONOS_RELEASE_EVENT=workflow_dispatch CHRONOS_RELEASE_SHA="${sha}" \
        CHRONOS_CI_RUNS_JSON=<(echo '[]') python3 -c '
import json, os, subprocess, sys, tempfile
from pathlib import Path
runs = Path(os.environ["CHRONOS_CI_RUNS_JSON"]) if False else None
' 2>/dev/null || true)"
    decision="$(python3 "${ROOT_DIR}/tools/release_gate.py" \
        --event workflow_dispatch --sha "${sha}" --runs-json /dev/null 2>/dev/null || true)"
    # empty runs file may fail parse; use literal empty list file
    local empty
    empty="$(mktemp)"
    echo '[]' > "${empty}"
    decision="$(python3 "${ROOT_DIR}/tools/release_gate.py" \
        --event workflow_dispatch --sha "${sha}" --runs-json "${empty}")"
    rm -f "${empty}"
    if echo "${decision}" | grep -q 'should_release=true'; then
        echo "Error: gate allowed dispatch without CI" >&2
        exit 1
    fi
    echo "[release] check PASS (next=${tag})"
}

cmd_runners() {
    cat <<'EOF'
Chronos release jobs use GitHub-hosted ubuntu-24.04 for the gate check so they do not
register or contend with Charon/Iris/Hephaestus self-hosted runners.

CI (`ci.yml`) also runs on ubuntu-24.04. Owner may later attach self-hosted runners to
this repository explicitly; this script never registers one.
EOF
}

cmd_prepare() {
    tools/ci/prepare_release.sh "$@"
}

cmd_trigger() {
    if [[ "${CHRONOS_RELEASE_PUBLISH:-}" != "1" ]]; then
        echo "Refusing trigger: set CHRONOS_RELEASE_PUBLISH=1 only with owner approval." >&2
        echo "Publication remains blocked. Use: ./tools/release.sh prepare" >&2
        exit 1
    fi
    echo "Error: remote workflow_dispatch not enabled in this local tree without owner push." >&2
    exit 1
}

main() {
    local cmd="${1:-}"
    shift || true
    case "${cmd}" in
        package) cmd_package "$@" ;;
        next-version) resolve_next_version ;;
        resolve-tag) resolve_tag "$@" ;;
        notes) cmd_notes "$@" ;;
        gate) cmd_gate "$@" ;;
        check) cmd_check "$@" ;;
        runners) cmd_runners "$@" ;;
        prepare) cmd_prepare "$@" ;;
        trigger) cmd_trigger "$@" ;;
        -h|--help|help|"") usage ;;
        *) echo "unknown: ${cmd}" >&2; usage; exit 2 ;;
    esac
}

main "$@"
