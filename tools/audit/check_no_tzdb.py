#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""CHR-CAL-006: fail if calendar sources or archives look like a time-zone database.

Usage:
  tools/audit/check_no_tzdb.py [--nm NM] [archive...]
With no archives, only the source tree under src/calendar is scanned.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CALENDAR = ROOT / "src" / "calendar"

# Source patterns that would indicate shipping IANA *zone* data or a resolver.
# Citing tzdb/leap-seconds.list as the leap-table URL is allowed (not zone data).
SOURCE_DENY = [
    re.compile(r"\bzoneinfo\b", re.I),
    re.compile(r"\btzdata\b", re.I),
    re.compile(r"std::chrono::tzdb"),
    re.compile(r"\bget_tzdb\b"),
    re.compile(r"\bAmerica/[A-Za-z_]+"),
    re.compile(r"\bEurope/[A-Za-z_]+"),
    re.compile(r"\bAsia/[A-Za-z_]+"),
    re.compile(r"\bPacific/[A-Za-z_]+"),
]

# Undefined/defined symbols that would pull a host tz database into a minimal build.
SYMBOL_DENY = [
    re.compile(r"^tzset$"),
    re.compile(r"^localtime$"),
    re.compile(r"^localtime_r$"),
    re.compile(r"^mktime$"),
    re.compile(r"^_ZNSt6chrono3tzdb"),
    re.compile(r"zoneinfo"),
]

SOURCE_SUFFIX = {".cpp", ".hpp", ".h", ".c", ".S", ".s", ".inc"}


def scan_sources() -> list[str]:
    hits: list[str] = []
    for path in CALENDAR.rglob("*"):
        if not path.is_file() or path.suffix not in SOURCE_SUFFIX:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        # Production sources: full deny list. Tests may mention civil times but not tz APIs.
        patterns = SOURCE_DENY if "tests" not in path.parts else SOURCE_DENY[:4]
        for pat in patterns:
            if pat.search(text):
                hits.append(f"{path.relative_to(ROOT)}: matches {pat.pattern}")
    return hits


def scan_archive(nm: str, archive: Path) -> list[str]:
    hits: list[str] = []
    out = subprocess.run(
        [nm, "-P", "-A", str(archive)], check=True, capture_output=True, text=True
    ).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        name = parts[1]
        for pat in SYMBOL_DENY:
            if pat.search(name):
                hits.append(f"{archive}: symbol {name} matches {pat.pattern}")
    return hits


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--nm", default="nm", help="nm binary (default: nm)")
    parser.add_argument("archives", nargs="*", type=Path, help="optional .a/.o to scan")
    args = parser.parse_args()

    hits = scan_sources()
    for archive in args.archives:
        hits.extend(scan_archive(args.nm, archive))

    if hits:
        print("check_no_tzdb: FAIL", file=sys.stderr)
        for h in hits:
            print(f"  {h}", file=sys.stderr)
        return 1
    print("check_no_tzdb: PASS (no tz database markers in src/calendar"
          + (f" + {len(args.archives)} archive(s)" if args.archives else "")
          + ")")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
