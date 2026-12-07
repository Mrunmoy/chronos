#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
#
# Commit-pinned source archive of HEAD (or TREEISH) for local recovery / release prep.
# Does not push, tag, or publish.
#
# Usage: tools/ci/make_source_archive.sh [output-dir] [treeish]
# Default output-dir: ~/chronos-recovery
# Default treeish: HEAD
#
# Writes:
#   chronos-<shortsha>.tar.gz
#   chronos-<shortsha>.tar.gz.sha256
#   chronos-<shortsha>.archive-manifest.txt
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

out_dir=${1:-${HOME}/chronos-recovery}
treeish=${2:-HEAD}
mkdir -p "$out_dir"

sha=$(git rev-parse "$treeish")
short=$(git rev-parse --short=12 "$treeish")
branch=$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo detached)
stamp=$(date -u +%Y%m%dT%H%M%SZ)
base="chronos-${short}"
archive="${out_dir}/${base}.tar.gz"
manifest="${out_dir}/${base}.archive-manifest.txt"
checksum="${archive}.sha256"

# Prefix keeps extracts self-describing; matches GitHub source archive layout.
git archive --format=tar.gz --prefix="chronos-${short}/" -o "$archive" "$treeish"
( cd "$out_dir" && sha256sum "$(basename "$archive")" >"$(basename "$checksum")" )

{
    echo "created_utc=$stamp"
    echo "treeish=$treeish"
    echo "commit=$sha"
    echo "short=$short"
    echo "branch=$branch"
    echo "archive=$archive"
    echo "sha256_file=$checksum"
    echo "sha256=$(awk '{print $1}' "$checksum")"
    echo "bytes=$(wc -c <"$archive" | tr -d ' ')"
    echo "note=local recovery archive only; not a published release"
} | tee "$manifest"

echo "make_source_archive: wrote $archive"
