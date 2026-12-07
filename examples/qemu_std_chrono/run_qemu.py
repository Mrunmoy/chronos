#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Boot an MPS2 firmware in qemu-system-arm, check its UART transcript and its link.

UART: every "CHECK" line must say PASS, "RESULT PASS" and "DONE" must appear, and nothing may
report PANIC or heap use.

Link (with --map/--nm): the C library and libstdc++ time entry points must resolve to Chronos
(the linker cross-reference names the defining archive member), no semihosting or libnosys
code may be linked, and with --zero-heap no allocator may be linked at all.

QEMU runs with -icount shift=3,sleep=off by default: virtual time advances 8 ns per guest
instruction and jumps straight to the next timer deadline while the guest sleeps in WFI, so
the run is deterministic and independent of host load. Semihosting is not enabled.
"""
import argparse
import os
import re
import selectors
import subprocess
import sys
import time

# Per C library: symbol -> archive member that must define it (substring of the cross-reference
# entry), and symbol -> member that must reference it (proving the standard entry point really
# routes through the hook).
EXPECTATIONS = {
    "newlib": {
        "defined": {
            "_gettimeofday": "libchronos_compat_newlib.a(hook_gettimeofday_newlib",
            "__wrap__ZNSt6chrono3_V212steady_clock3nowEv": "libchronos_compat_newlib.a(hook_libstdcxx_steady_clock",
            "clock_gettime": "libchronos_compat_newlib.a(hook_clock_gettime",
            "clock_settime": "libchronos_compat_newlib.a(hook_clock_gettime",
            "clock_getres": "libchronos_compat_newlib.a(hook_clock_gettime",
            "nanosleep": "libchronos_compat_newlib.a(hook_sleep",
            "usleep": "libchronos_compat_newlib.a(hook_sleep",
            "sleep": "libchronos_compat_newlib.a(hook_sleep",
            "chronos_gettimeofday": "libchronos_compat.a(posix_clock",
        },
        "referenced": {
            "_gettimeofday": "libc_nano.a(libc_a-gettimeofdayr.o)",
            "_gettimeofday_r": "libc_nano.a(libc_a-time.o)",
            "gettimeofday": "libstdc++_nano.a(chrono.o)",
            "__wrap__ZNSt6chrono3_V212steady_clock3nowEv": "libstdc++_nano.a(thread.o)",
        },
    },
    "picolibc": {
        "defined": {
            "gettimeofday": "libchronos_compat_picolibc.a(hook_gettimeofday_picolibc",
            "clock_gettime": "libchronos_compat_picolibc.a(hook_clock_gettime",
            "clock_settime": "libchronos_compat_picolibc.a(hook_clock_gettime",
            "nanosleep": "libchronos_compat_picolibc.a(hook_sleep",
            "chronos_gettimeofday": "libchronos_compat.a(posix_clock",
        },
        "referenced": {
            "gettimeofday": "libc.a(libc_time_time.c.o)",
        },
    },
}
OPTIONAL_SYMBOLS = ("sleep", "usleep", "clock_settime", "clock_getres")
FORBIDDEN_MEMBERS = [r"librdimon", r"libnosys", r"libsemihost", r"rdimon-crt0", r"crt0-semihost"]
FORBIDDEN_SYMBOLS = [r"^initialise_monitor_handles$", r"^_swi", r"^sys_semihost", r"^_ZNSt6chrono3_V212steady_clock3nowEv$"]
HEAP_SYMBOLS = [r"^malloc$", r"^_malloc_r$", r"^calloc$", r"^realloc$", r"^free$", r"^_free_r$",
                r"^_Znw", r"^_Zna", r"^_sbrk_r$"]


def run_qemu(args):
    cmd = [args.qemu, "-M", args.machine, "-display", "none", "-monitor", "none",
           "-serial", "stdio", "-kernel", args.elf]
    if args.icount:
        cmd += ["-icount", args.icount]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    sel = selectors.DefaultSelector()
    sel.register(proc.stdout, selectors.EVENT_READ)
    buf = b""
    deadline = time.monotonic() + args.timeout
    try:
        while time.monotonic() < deadline:
            if not sel.select(timeout=0.2):
                if proc.poll() is not None:
                    break
                continue
            chunk = os.read(proc.stdout.fileno(), 4096)
            if not chunk:
                break
            buf += chunk
            text = buf.decode(errors="replace").replace("\r", "")
            if re.search(args.done, text[: text.rfind("\n") + 1], re.M):
                break
    finally:
        proc.kill()
        proc.wait()
    return buf.decode(errors="replace").replace("\r", ""), cmd


def check_transcript(text, errors, args):
    checks = re.findall(r"^CHECK (PASS|FAIL) (\S+)$", text, re.M)
    if not checks and not args.no_checks:
        errors.append("no CHECK lines in the UART transcript")
    for verdict, name in checks:
        if verdict != "PASS":
            errors.append(f"firmware check failed: {name}")
    if not re.search(args.done, text, re.M):
        errors.append(f"firmware never printed a line matching {args.done!r} (timeout or crash)")
    if args.expect_result and "RESULT PASS" not in text.splitlines():
        errors.append("RESULT PASS missing")
    for bad in ("PANIC", "HEAP:"):
        if bad in text:
            errors.append(f"transcript reports {bad}")
    return len(checks)


def parse_cref(map_text):
    """symbol -> [defining file, referencing files...] from the --cref table."""
    table = {}
    lines = map_text.split("Cross Reference Table", 1)[-1].splitlines()
    current = None
    for line in lines:
        m = re.match(r"^(\S+)\s+(\S.*)$", line)
        if m and m.group(1) != "Symbol":
            current = m.group(1)
            table[current] = [m.group(2).strip()]
        elif current and line.startswith(" ") and line.strip():
            table[current].append(line.strip())
    return table


def parse_map_sizes(map_text):
    """Bytes of allocated input sections per contributor, split into text/data/bss.

    Mergeable string-literal sections (.rodata.*.str1.N) are merged across objects and the map
    lists them before merging, so they are left out here; check_link() reports them as the
    difference to the image's own section sizes.
    """
    body = map_text.split("Linker script and memory map", 1)[-1].split("Cross Reference Table", 1)[0]
    sizes = {}
    out_section = None
    pending = None
    for line in body.splitlines():
        m = re.match(r"^(\.\S+)", line)
        if m:
            out_section = m.group(1)
            continue
        m = re.match(r"^ (\.\S+|COMMON)\s*$", line)
        if m:
            pending = m.group(1)
            continue
        m = re.match(r"^ ?(\.\S+|COMMON)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$", line)
        if not m or out_section is None:
            pending = None
            continue
        name = m.group(1) or pending or ""
        pending = None
        size = int(m.group(3), 16)
        origin = m.group(4).strip()
        if size == 0 or out_section == ".stack" or out_section.startswith(".debug") \
                or out_section in (".comment", ".ARM.attributes"):
            continue
        if name.startswith(".rodata") and re.search(r"\.str\d", name):
            continue
        kind = "bss" if out_section == ".bss" else "data" if out_section == ".data" else "text"
        key = contributor(origin)
        sizes.setdefault(key, {"text": 0, "data": 0, "bss": 0})[kind] += size
    return sizes


def contributor(origin):
    if re.search(r"libchronos_board_[a-z0-9_]+\.a\(", origin) \
            or "chronos_example_mps2_board" in origin or "sbrk_" in origin:
        return "board"
    m = re.search(r"lib(chronos_[a-z_]+)\.a\(", origin)
    if m:
        return m.group(1)
    if "/app/" in origin or "portable_clock" in origin:
        return "application"
    m = re.search(r"/(lib[^/]+\.a)\(", origin)
    if m:
        return m.group(1)
    return os.path.basename(origin)


def check_link(args, errors, report):
    with open(args.map, encoding="utf-8", errors="replace") as f:
        map_text = f.read()
    cref = parse_cref(map_text)
    report.append("symbol resolution (linker cross reference):")
    expect = EXPECTATIONS[args.libc]
    for sym, owner in expect["defined"].items():
        entry = cref.get(sym)
        if entry is None:
            if sym in OPTIONAL_SYMBOLS:
                continue  # not referenced by this firmware
            errors.append(f"{sym} is not linked")
            continue
        definer = entry[0]
        ok = owner in definer
        report.append(f"  {sym:48s} defined by {os.path.basename(definer)}")
        if not ok:
            errors.append(f"{sym} resolves to {definer}, expected {owner}")
    for sym, referrer in expect["referenced"].items():
        entry = cref.get(sym, [])
        if not any(referrer in e for e in entry[1:]):
            errors.append(f"{sym} is not referenced by {referrer}")
        else:
            report.append(f"  {sym:48s} referenced by {referrer}")
    for pat in FORBIDDEN_MEMBERS:
        if re.search(pat, map_text.split("Discarded input sections", 1)[0]):
            errors.append(f"forbidden runtime linked: {pat}")

    nm = subprocess.run([args.nm, args.elf], check=True, capture_output=True, text=True).stdout
    names = [l.split()[-1] for l in nm.splitlines() if l.strip()]
    for pat in FORBIDDEN_SYMBOLS:
        hits = [n for n in names if re.search(pat, n)]
        if hits:
            errors.append(f"forbidden symbol linked: {hits}")
    if args.zero_heap:
        hits = [n for n in names if any(re.search(p, n) for p in HEAP_SYMBOLS)]
        if hits:
            errors.append(f"allocator linked into a zero-heap image: {hits}")
        else:
            report.append("heap: no allocator symbol (malloc/free/new/_sbrk_r) in the image")
    if args.objdump:
        dis = subprocess.run([args.objdump, "-d", args.elf], check=True, capture_output=True,
                             text=True).stdout
        if re.search(r"\bbkpt\s+0x00ab\b|\bsvc\s+0x00123456\b", dis):
            errors.append("semihosting trap instruction present")
        else:
            report.append("semihosting: no BKPT 0xAB / SVC 0x123456 instruction in the image")

    sizes = parse_map_sizes(map_text)
    image = {"text": 0, "data": 0, "bss": 0}
    size_lines = []
    if args.size:
        out = subprocess.run([args.size, "-A", args.elf], check=True, capture_output=True,
                             text=True).stdout
        for line in out.splitlines():
            m = re.match(r"^\.(vectors|text|ARM\.exidx|init_array|data|bss)\s+(\d+)", line)
            if m:
                size_lines.append("  " + line)
                kind = m.group(1) if m.group(1) in ("data", "bss") else "text"
                image[kind] += int(m.group(2))
            elif line.startswith(".stack"):
                size_lines.append("  " + line)
    report.append("allocated bytes by contributor (text incl. rodata/exidx | data | bss):")
    total = {"text": 0, "data": 0, "bss": 0}
    chronos = {"text": 0, "data": 0, "bss": 0}
    for key in sorted(sizes, key=lambda k: -sum(sizes[k].values())):
        s = sizes[key]
        report.append(f"  {key:34s} {s['text']:7d} {s['data']:6d} {s['bss']:6d}")
        for k in total:
            total[k] += s[k]
            if key.startswith("chronos_"):
                chronos[k] += s[k]
    if image["text"] >= total["text"]:
        report.append(f"  {'string literals (merged, all)':34s} {image['text'] - total['text']:7d} "
                      f"{0:6d} {0:6d}")
    report.append(f"  {'chronos libraries (excl. strings)':34s} {chronos['text']:7d} "
                  f"{chronos['data']:6d} {chronos['bss']:6d}")
    if size_lines:
        report.append(f"image ({os.path.basename(args.size)} -A): text {image['text']} data "
                      f"{image['data']} bss {image['bss']} (+ stack region below)")
        report += size_lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--machine", required=True)
    ap.add_argument("--elf", required=True)
    ap.add_argument("--map")
    ap.add_argument("--nm")
    ap.add_argument("--size")
    ap.add_argument("--objdump")
    ap.add_argument("--icount", default="shift=3,sleep=off")
    ap.add_argument("--libc", choices=sorted(EXPECTATIONS), default="newlib")
    ap.add_argument("--timeout", type=float, default=60.0)
    ap.add_argument("--expect-result", action="store_true")
    ap.add_argument("--done", default=r"^DONE$", help="regex of the line that ends the run")
    ap.add_argument("--no-checks", action="store_true", help="firmware prints no CHECK lines")
    ap.add_argument("--zero-heap", action="store_true")
    ap.add_argument("--expect-line", action="append", default=[], help="regex that must match a line")
    ap.add_argument("--report")
    args = ap.parse_args()

    text, cmd = run_qemu(args)
    errors = []
    report = ["command: " + " ".join(cmd), "", "UART transcript:", text.rstrip(), ""]
    n = check_transcript(text, errors, args)
    for pat in args.expect_line:
        if not re.search(pat, text, re.M):
            errors.append(f"no transcript line matches {pat!r}")
    if args.map and args.nm:
        check_link(args, errors, report)
    report.append("")
    report.append(f"{n} firmware checks; " + ("all passed" if not errors else f"{len(errors)} problem(s)"))
    report += ["ERROR: " + e for e in errors]
    out = "\n".join(report) + "\n"
    sys.stdout.write(out)
    if args.report:
        with open(args.report, "w", encoding="utf-8") as f:
            f.write(out)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
