#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Fail if Chronos library objects reference heap, exception or RTTI machinery.

Usage: check_symbols.py --nm <nm> [--allow REGEX ...] <archive-or-object>...
Undefined references and defined RTTI objects are both checked, so header templates are
covered when they are instantiated into a probe object.
"""
import argparse
import re
import subprocess
import sys

DENY_UNDEFINED = [
    (r"^(malloc|calloc|realloc|free|aligned_alloc|posix_memalign|memalign|valloc|strdup|strndup|_malloc_r|_free_r|_calloc_r|_realloc_r)$", "heap allocation"),
    (r"^_Zn[wa][jmy]", "operator new"),
    (r"^_Zd[la]Pv", "operator delete"),
    (r"^__cxa_(throw|allocate_exception|begin_catch|end_catch|rethrow|free_exception)$", "exceptions"),
    (r"^__gxx_personality_v0$", "exception personality"),
    (r"^_Unwind_Resume$", "exception unwinding"),
    (r"^_ZSt\d+__throw_", "libstdc++ throwing helper"),
    (r"^__dynamic_cast$", "RTTI dynamic_cast"),
    (r"^_ZTI", "RTTI typeinfo reference"),
    (r"^(atexit|__cxa_atexit)$", "static destructor registration"),
    # Atomics the target cannot do inline (e.g. 64-bit on Cortex-M) become libatomic calls,
    # which bare-metal toolchains do not provide and which may take locks.
    (r"^__atomic_", "out-of-line atomic (libatomic) call"),
    (r"^__sync_", "out-of-line __sync atomic call"),
]
DENY_DEFINED = [
    (r"^_ZTI", "RTTI typeinfo emitted"),
    (r"^_ZTS", "RTTI type name emitted"),
]


def symbols(nm: str, path: str):
    out = subprocess.run([nm, "-P", "-A", path], check=True, capture_output=True, text=True).stdout
    for line in out.splitlines():
        # "<archive>[<member>]: <name> <type> ..." with -A -P
        head, _, rest = line.partition(": ")
        fields = rest.split()
        if len(fields) < 2:
            continue
        yield head, fields[0], fields[1]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--nm", default="nm")
    ap.add_argument("--allow", action="append", default=[], help="regex of symbols to permit")
    ap.add_argument("paths", nargs="+")
    args = ap.parse_args()
    allow = [re.compile(a) for a in args.allow]
    violations = []
    checked = 0
    for path in args.paths:
        for member, name, kind in symbols(args.nm, path):
            checked += 1
            if any(a.search(name) for a in allow):
                continue
            rules = DENY_UNDEFINED if kind == "U" else DENY_DEFINED if kind in "TtDdRrVvWw" else []
            for pattern, why in rules:
                if re.search(pattern, name):
                    violations.append(f"{member}: {name} ({why})")
    for v in violations:
        print("VIOLATION", v)
    print(f"checked {checked} symbols in {len(args.paths)} file(s): {len(violations)} violation(s)")
    return 1 if violations else 0


if __name__ == "__main__":
    sys.exit(main())
