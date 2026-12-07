#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Code and static-data size of every Chronos module archive in ARM cross builds, as markdown.

Reads the module archives (``libchronos_<module>.a``) of each build directory with
``arm-none-eabi-size`` (Berkeley format, totals over all members) and, when present, the linked
firmware images of a build that has examples (e.g. ``arm-qemu-mps2``).

Archive figures are the sum of every object compiled into the module: an upper bound on what a
firmware links, since builds use -ffunction-sections/-fdata-sections and --gc-sections drops
unused code. Linked image figures are what an example firmware really contains.

Usage:
    tools/ci/size_report.py [BUILD_DIR ...] [--size arm-none-eabi-size]
Default build directories: build/arm-cortex-m0plus, -m4, -m7, -a9 (those that exist), plus
build/arm-qemu-mps2 for firmware images.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

DEFAULT_DIRS = ["arm-cortex-m0plus", "arm-cortex-m4", "arm-cortex-m7", "arm-cortex-a9",
                "arm-qemu-mps2", "arm-qemu-mps2-m3", "arm-qemu-mps2-m7", "arm-qemu-microbit"]


def berkeley_totals(size_tool: str, path: pathlib.Path) -> tuple[int, int, int]:
    """(text, data, bss) summed over all members of an archive or for one ELF file."""
    out = subprocess.run([size_tool, "-B", "-t", str(path)], check=True, capture_output=True,
                         text=True).stdout.splitlines()
    rows = [line.split() for line in out[1:] if line.strip()]
    total = rows[-1]  # "(TOTALS)" line, or the single row for an ELF file
    return int(total[0]), int(total[1]), int(total[2])


def cache_value(build: pathlib.Path, key: str) -> str:
    cache = build / "CMakeCache.txt"
    if not cache.exists():
        return ""
    m = re.search(rf"^{re.escape(key)}:[A-Z]+=(.*)$", cache.read_text(), re.MULTILINE)
    return m.group(1) if m else ""


def archives(build: pathlib.Path) -> dict[str, pathlib.Path]:
    found = {}
    for lib in sorted((build / "src").rglob("libchronos_*.a")):
        if "tests" in lib.parts:
            continue
        found[lib.name[len("libchronos_"):-len(".a")]] = lib
    return found


def firmware_images(build: pathlib.Path) -> list[pathlib.Path]:
    images = []
    for f in sorted((build / "examples").rglob("*")):
        if f.is_file() and (f.suffix == ".elf" or (f.suffix == "" and f.stat().st_mode & 0o111)):
            if f.read_bytes()[:4] == b"\x7fELF":
                images.append(f)
    return images


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("builds", nargs="*", type=pathlib.Path)
    ap.add_argument("--size", default="arm-none-eabi-size")
    args = ap.parse_args()

    builds = args.builds or [pathlib.Path("build") / d for d in DEFAULT_DIRS]
    builds = [b for b in builds if (b / "CMakeCache.txt").exists()]
    if not builds:
        print("no configured ARM build directory found", file=sys.stderr)
        return 1

    commit = subprocess.run(["git", "rev-parse", "--short", "HEAD"], capture_output=True,
                            text=True).stdout.strip() or "unknown"
    tool = subprocess.run([args.size, "--version"], capture_output=True,
                          text=True).stdout.splitlines()[0]
    print("# Chronos ARM size report\n")
    print(f"- Commit: {commit}")
    print(f"- Tool: {tool}")
    print("- Archive figures: all objects of a module (upper bound; the linker drops unused "
          "sections). Bytes, Berkeley format: text includes read-only data.\n")

    columns = []  # (label, {module: (text, data, bss)})
    for b in builds:
        mods = archives(b)
        if not mods:
            continue
        cpu = cache_value(b, "CHRONOS_ARM_CPU") or b.name
        build_type = cache_value(b, "CMAKE_BUILD_TYPE")
        label = f"{cpu} ({build_type})" if build_type else cpu
        if any(label == c[0] for c in columns):
            continue  # e.g. arm-qemu-mps2 repeats the cortex-m4 library build
        columns.append((label, {m: berkeley_totals(args.size, p) for m, p in mods.items()}))

    if columns:
        modules = sorted({m for _, sizes in columns for m in sizes})
        print("## Module archives: text / data / bss (bytes)\n")
        print("| Module | " + " | ".join(c[0] for c in columns) + " |")
        print("|---|" + "---:|" * len(columns))
        for m in modules:
            cells = []
            for _, sizes in columns:
                t = sizes.get(m)
                cells.append(f"{t[0]} / {t[1]} / {t[2]}" if t else "—")
            print(f"| {m} | " + " | ".join(cells) + " |")
        totals = []
        for _, sizes in columns:
            totals.append(" / ".join(str(sum(v[i] for v in sizes.values())) for i in range(3)))
        print("| **all modules** | " + " | ".join(totals) + " |\n")

    for b in builds:
        images = firmware_images(b)
        if not images:
            continue
        print(f"## Linked firmware images ({b.name})\n")
        print("| Image | text | data | bss |\n|---|---:|---:|---:|")
        for img in images:
            t = berkeley_totals(args.size, img)
            print(f"| {img.relative_to(b)} | {t[0]} | {t[1]} | {t[2]} |")
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
