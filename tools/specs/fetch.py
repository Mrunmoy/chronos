#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy
"""Reproducible acquisition of the specifications listed in tools/specs/manifest.json.

Files are cached outside version control (default: references/cache/, or $CHRONOS_SPEC_CACHE,
or --cache-dir). Nothing fetched here is committed or redistributed; only the manifest with
URLs, revisions and SHA-256 checksums is.

Modes:
  fetch.py                     download missing artifacts and check them against the manifest
  fetch.py --verify            hash the cache against the manifest (no network)
  fetch.py --offline           report acquisition status and cache state (no network)
  fetch.py --check-metadata    compare recorded RFC relationships/errata with rfc-editor.org
  fetch.py --update-manifest   record SHA-256/size of fetched artifacts (after review)

Exit status: 0 ok, 1 verification/metadata mismatch or download failure, 2 usage error.
Standard library only.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import sys
import tempfile
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
MANIFEST = pathlib.Path(__file__).resolve().with_name("manifest.json")
USER_AGENT = "chronos-spec-fetch/1 (python-urllib)"
STATUSES = {"downloaded", "paywalled", "blocked-by-host", "not-applicable"}
LARGE_BYTES = 50 * 1024 * 1024
CHUNK = 1 << 16


# ── helpers ─────────────────────────────────────────────────────

def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(CHUNK), b""):
            h.update(block)
    return h.hexdigest()


def load_manifest() -> dict:
    with MANIFEST.open(encoding="utf-8") as f:
        data = json.load(f)
    ids = set()
    for spec in data["specs"]:
        if spec["id"] in ids:
            raise SystemExit(f"manifest: duplicate id {spec['id']}")
        ids.add(spec["id"])
        if spec["status"] not in STATUSES:
            raise SystemExit(f"manifest: {spec['id']}: unknown status {spec['status']}")
        if spec["status"] == "downloaded" and not spec.get("artifacts"):
            raise SystemExit(f"manifest: {spec['id']}: downloaded but no artifacts")
    return data


def save_manifest(data: dict) -> None:
    text = json.dumps(data, indent=2, ensure_ascii=False) + "\n"
    MANIFEST.write_text(text, encoding="utf-8")


def cache_path(cache: pathlib.Path, spec: dict, art: dict) -> pathlib.Path:
    return cache / spec["id"] / art["file"]


def is_large(art: dict) -> bool:
    return bool(art.get("large")) or int(art.get("bytes") or 0) > LARGE_BYTES


def selected(data: dict, only: list[str] | None) -> list[dict]:
    specs = data["specs"]
    if not only:
        return specs
    known = {s["id"] for s in specs}
    unknown = [i for i in only if i not in known]
    if unknown:
        raise SystemExit(f"unknown id(s): {', '.join(unknown)}")
    return [s for s in specs if s["id"] in only]


def http_get(url: str, dest: pathlib.Path, timeout: float) -> tuple[int, str]:
    """Download url to dest atomically. Returns (http_status, sha256)."""
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    dest.parent.mkdir(parents=True, exist_ok=True)
    h = hashlib.sha256()
    fd, tmp = tempfile.mkstemp(dir=dest.parent, prefix=".part-")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp, os.fdopen(fd, "wb") as out:
            status = resp.status
            for block in iter(lambda: resp.read(CHUNK), b""):
                h.update(block)
                out.write(block)
        os.replace(tmp, dest)
        return status, h.hexdigest()
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


# ── modes ───────────────────────────────────────────────────────

def do_fetch(data: dict, specs: list[dict], cache: pathlib.Path, args) -> int:
    failures = 0
    changed = False
    for spec in specs:
        for art in spec.get("artifacts", []):
            dest = cache_path(cache, spec, art)
            label = f"{spec['id']}/{art['file']}"
            expected = art.get("sha256")
            if is_large(art) and not args.include_large and not dest.exists():
                print(f"SKIP-LARGE  {label}  (use --include-large)")
                continue
            if dest.exists() and expected and not args.refresh:
                if sha256_file(dest) == expected:
                    print(f"CACHED      {label}")
                    continue
            staging = dest.with_name(dest.name + ".new")
            try:
                status, digest = http_get(art["url"], staging, args.timeout)
            except urllib.error.HTTPError as e:
                print(f"HTTP-{e.code}    {label}  {art['url']}")
                failures += 1
                continue
            except (urllib.error.URLError, OSError, TimeoutError) as e:
                print(f"ERROR       {label}  {e}")
                failures += 1
                continue
            if expected and digest != expected and not args.update_manifest:
                kind = "UPSTREAM-CHANGED" if art.get("mutable") else "MISMATCH"
                print(f"{kind:<11} {label}  expected {expected[:16]}... got {digest[:16]}... "
                      f"(kept as {staging.name}; review, then --update-manifest)")
                if not art.get("mutable"):
                    failures += 1
                continue
            os.replace(staging, dest)
            if args.update_manifest and (digest != expected or not art.get("bytes")):
                art["sha256"] = digest
                art["bytes"] = dest.stat().st_size
                changed = True
                print(f"RECORDED    {label}  {digest}")
            elif not expected:
                print(f"UNPINNED    {label}  {digest} (run with --update-manifest to record)")
            else:
                print(f"OK          {label}  HTTP {status}")
    if changed:
        save_manifest(data)
        print(f"manifest updated: {MANIFEST.relative_to(ROOT)}")
    return 1 if failures else 0


def do_verify(specs: list[dict], cache: pathlib.Path, args) -> int:
    bad = 0
    for spec in specs:
        for art in spec.get("artifacts", []):
            dest = cache_path(cache, spec, art)
            label = f"{spec['id']}/{art['file']}"
            if not art.get("sha256"):
                print(f"UNPINNED    {label}")
                bad += 1
            elif not dest.exists():
                if is_large(art) and not args.include_large:
                    print(f"SKIP-LARGE  {label}")
                    continue
                print(f"MISSING     {label}")
                bad += 1
            elif sha256_file(dest) != art["sha256"]:
                print(f"MISMATCH    {label}")
                bad += 1
            else:
                print(f"OK          {label}")
    print(f"verify: {'FAILED' if bad else 'ok'} ({bad} problem(s))")
    return 1 if bad else 0


def do_offline(specs: list[dict], cache: pathlib.Path) -> int:
    width = max(len(s["id"]) for s in specs)
    for spec in specs:
        arts = spec.get("artifacts", [])
        present = sum(1 for a in arts if cache_path(cache, spec, a).exists())
        cached = f"{present}/{len(arts)} cached" if arts else "-"
        print(f"{spec['id']:<{width}}  {spec['status']:<15}  {cached:<11}  {spec['revision']}")
    counts: dict[str, int] = {}
    for spec in specs:
        counts[spec["status"]] = counts.get(spec["status"], 0) + 1
    print("summary: " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())))
    return 0


def do_check_metadata(specs: list[dict], args) -> int:
    """Compare recorded RFC relationships and errata presence with rfc-editor.org metadata."""
    problems = 0
    for spec in specs:
        rfc = spec.get("rfc")
        if not rfc:
            continue
        url = f"https://www.rfc-editor.org/rfc/rfc{rfc}.json"
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(req, timeout=args.timeout) as resp:
                meta = json.load(resp)
        except (urllib.error.URLError, OSError, TimeoutError, ValueError) as e:
            print(f"ERROR       {spec['id']}  {e}")
            problems += 1
            continue
        diffs = []
        for key in ("obsoletes", "obsoleted_by", "updates", "updated_by"):
            remote = sorted(meta.get(key) or [])
            local = sorted(spec.get(key) or [])
            if remote != local:
                diffs.append(f"{key}: manifest {local} vs rfc-editor {remote}")
        has_errata = meta.get("errata_url") is not None
        recorded = bool(spec.get("errata", {}).get("exist"))
        if recorded != has_errata:
            diffs.append(f"errata exist: manifest {recorded} vs rfc-editor {has_errata}")
        if diffs:
            problems += 1
            print(f"DIFF        {spec['id']}: " + "; ".join(diffs))
        else:
            print(f"OK          {spec['id']}")
    return 1 if problems else 0


def main(argv: list[str]) -> int:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--verify", action="store_true", help="check cached files against checksums")
    mode.add_argument("--offline", action="store_true", help="report status without network")
    mode.add_argument("--check-metadata", action="store_true",
                      help="compare RFC relationships with rfc-editor.org")
    p.add_argument("--only", help="comma-separated manifest ids")
    p.add_argument("--cache-dir", type=pathlib.Path,
                   default=pathlib.Path(os.environ.get("CHRONOS_SPEC_CACHE",
                                                       ROOT / "references" / "cache")))
    p.add_argument("--include-large", action="store_true",
                   help=f"also fetch/verify artifacts larger than {LARGE_BYTES >> 20} MiB")
    p.add_argument("--refresh", action="store_true", help="re-download even if cached and valid")
    p.add_argument("--update-manifest", action="store_true",
                   help="record checksums of fetched artifacts in the manifest")
    p.add_argument("--timeout", type=float, default=120.0)
    args = p.parse_args(argv)

    data = load_manifest()
    specs = selected(data, args.only.split(",") if args.only else None)
    cache = args.cache_dir.resolve()
    if args.offline:
        return do_offline(specs, cache)
    if args.verify:
        return do_verify(specs, cache, args)
    if args.check_metadata:
        return do_check_metadata(specs, args)
    return do_fetch(data, specs, cache, args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
