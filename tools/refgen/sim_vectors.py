#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Independent reference vectors for chronos::sim (PRNG, transforms, oscillator phase).

Written separately from the C++ implementation, from the algorithm descriptions in
src/sim/include/chronos/sim/random.hpp and oscillator.hpp:

* xoshiro256** / splitmix64 / Lemire bounded integers: exact integer arithmetic.
* log, normal and exponential transforms: Python's math.log (the C++ side uses its own
  libm-free log), so these are compared with a tolerance.
* Oscillator phase, two ways:
  - "exact": the documented segment/fixed-point algorithm re-implemented here with Python
    integers and IEEE doubles (Python floats perform the same correctly rounded operations);
  - "analytic": the exact integral of the continuous frequency model with Fractions, which
    checks the physics independently of the segmentation scheme.

Regenerate with:
    python3 tools/refgen/sim_vectors.py > src/sim/tests/vectors/sim_vectors.inc
"""
import math
from fractions import Fraction

M64 = (1 << 64) - 1
DEN = (10**9) << 48
NS_PER_S = 10**9
NS_PER_DAY = 86_400 * NS_PER_S


# ── generator ───────────────────────────────────────────────────

class SplitMix:
    def __init__(self, state):
        self.state = state & M64

    def next(self):
        self.state = (self.state + 0x9E3779B97F4A7C15) & M64
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M64
        return z ^ (z >> 31)


def derive_seed(seed, stream):
    inner = SplitMix(stream).next()
    return SplitMix(seed ^ inner).next()


def rotl(x, k):
    return ((x << k) | (x >> (64 - k))) & M64


class Xoshiro:
    def __init__(self, seed):
        sm = SplitMix(seed)
        self.s = [sm.next() for _ in range(4)]
        if not any(self.s):
            self.s[0] = 1
        self.cached = None

    def next(self):
        s = self.s
        result = (rotl((s[1] * 5) & M64, 7) * 9) & M64
        t = (s[1] << 17) & M64
        s[2] ^= s[0]
        s[3] ^= s[1]
        s[1] ^= s[2]
        s[0] ^= s[3]
        s[2] ^= t
        s[3] = rotl(s[3], 45)
        return result

    def uniform01(self):
        return (self.next() >> 11) / float(1 << 53)

    def below(self, n):
        m = self.next() * n
        low = m & M64
        if low < n:
            threshold = ((1 << 64) - n) % n
            while low < threshold:
                m = self.next() * n
                low = m & M64
        return m >> 64

    def normal(self, mean, sd):
        if self.cached is not None:
            v = self.cached
            self.cached = None
            return mean + sd * v
        while True:
            u = 2.0 * self.uniform01() - 1.0
            v = 2.0 * self.uniform01() - 1.0
            s = u * u + v * v
            if s >= 1.0 or s == 0.0:
                continue
            f = math.sqrt(-2.0 * math.log(s) / s)
            self.cached = v * f
            return mean + sd * (u * f)

    def exponential(self, mean):
        return -mean * math.log(1.0 - self.uniform01())


# ── oscillator ──────────────────────────────────────────────────

def round_half_away(x):
    a = abs(x)
    t = math.floor(a)
    if a - t >= 0.5:
        t += 1
    return -t if x < 0 else t


class Oscillator:
    """Segment/fixed-point model exactly as documented in oscillator.hpp."""

    def __init__(self, c):
        self.c = c
        self.rw_sd = c["rw"] * 1e-6 * math.sqrt(float(c["segment"]) / 1e9)
        self.rng = Xoshiro(c["seed"])
        self.rw = 0.0
        self.steps_sum = 0.0
        self.steps = sorted(c["steps"])
        self.t_end = 0
        self.whole_end = c["initial"]
        self.rem_end = 0
        self.segments = []

    def temperature(self, t):
        prof = self.c["temp"]
        if not prof:
            return self.c["turnover"]
        if t <= prof[0][0]:
            return prof[0][1]
        if t >= prof[-1][0]:
            return prof[-1][1]
        for (ta, ca), (tb, cb) in zip(prof, prof[1:]):
            if ta <= t < tb:
                frac = float(t - ta) / float(tb - ta)
                return ca + (cb - ca) * frac
        raise AssertionError

    def y_for(self, t0, t1):
        c = self.c
        mid = t0 + (t1 - t0) // 2
        dt_c = self.temperature(t0 + (t1 - t0) // 2) - c["turnover"]
        y = c["offset"] * 1e-6
        y += (c["aging"] * 1e-6) * (float(mid) / float(NS_PER_DAY))
        y += (c["c1"] * dt_c + c["c2"] * (dt_c * dt_c)) * 1e-6
        y += self.rw
        y += self.steps_sum
        return y

    def generate(self):
        seg = self.c["segment"]
        t0 = self.t_end
        while self.steps and self.steps[0][0] <= t0:
            self.steps_sum += self.steps[0][1] * 1e-6
            self.steps.pop(0)
        if self.rw_sd != 0.0 and t0 > 0 and t0 % seg == 0:
            self.rw += self.rng.normal(0.0, self.rw_sd)
        t1 = (t0 // seg + 1) * seg
        if self.steps and self.steps[0][0] < t1:
            t1 = self.steps[0][0]
        y = self.y_for(t0, t1)
        y_q = round_half_away(y * float(1 << 48))
        rate = self.c["hz"] * ((1 << 48) + y_q)
        self.segments.append((t0, t1, self.whole_end, self.rem_end, rate))
        total = self.rem_end + rate * (t1 - t0)
        self.whole_end = (self.whole_end + total // DEN) & M64
        self.rem_end = total % DEN
        self.t_end = t1

    def ticks_at(self, t):
        while self.t_end <= t:
            self.generate()
        for t0, t1, w0, r0, rate in reversed(self.segments):
            if t0 <= t:
                return (w0 + (r0 + rate * (t - t0)) // DEN) & M64
        raise AssertionError


def analytic_ticks(c, t):
    """Exact integral of f * (1 + y(t)) for the continuous model (no random walk)."""
    hz = Fraction(c["hz"])
    ns = Fraction(NS_PER_S)
    ppm = Fraction(1, 10**6)

    def integral_y(a, b):
        # constant + aging + temperature over [a, b) where temperature is linear in t
        total = Fraction(c["offset"]) * ppm * (b - a)
        aging = Fraction(c["aging"]) * ppm / NS_PER_DAY
        total += aging * (Fraction(b * b) - Fraction(a * a)) / 2
        # temperature contribution: integrate c1*d + c2*d^2 with d linear on [a, b)
        da = Fraction(temp_exact(c, a)) - Fraction(c["turnover"])
        db = Fraction(temp_exact(c, b)) - Fraction(c["turnover"])
        if b > a:
            c1 = Fraction(c["c1"]) * ppm
            c2 = Fraction(c["c2"]) * ppm
            total += (b - a) * (c1 * (da + db) / 2 + c2 * (da * da + da * db + db * db) / 3)
        return total

    edges = sorted({0, t} | {p[0] for p in c["temp"] if 0 < p[0] < t}
                   | {s[0] for s in c["steps"] if 0 < s[0] < t})
    y_int = Fraction(0)
    for a, b in zip(edges, edges[1:]):
        y_int += integral_y(a, b)
        step = sum(Fraction(s[1]) * ppm for s in c["steps"] if s[0] <= a)
        y_int += step * (b - a)
    return float(Fraction(c["initial"]) + hz * (Fraction(t) + y_int) / ns)


def temp_exact(c, t):
    prof = c["temp"]
    if not prof:
        return Fraction(c["turnover"])
    if t <= prof[0][0]:
        return Fraction(prof[0][1])
    if t >= prof[-1][0]:
        return Fraction(prof[-1][1])
    for (ta, ca), (tb, cb) in zip(prof, prof[1:]):
        if ta <= t <= tb:
            return Fraction(ca) + (Fraction(cb) - Fraction(ca)) * Fraction(t - ta, tb - ta)
    raise AssertionError


HOUR = 3600 * NS_PER_S
CASES = [
    # constant offset and aging: midpoint rule is exact for the linear term
    dict(hz=24_000_000, offset=37.5, aging=0.5, turnover=25.0, c1=0.0, c2=0.0, rw=0.0, seed=0,
         segment=NS_PER_S, initial=0, temp=[], steps=[], tol=1, duration=3 * 24 * HOUR),
    # 32.768 kHz tuning fork across a temperature profile
    dict(hz=32_768, offset=-5.0, aging=0.0, turnover=25.0, c1=0.0, c2=-0.034, rw=0.0, seed=0,
         segment=10 * NS_PER_S, initial=0xFFFF0000, temp=[(0, 25.0), (6 * HOUR, 45.0),
                                                           (12 * HOUR, -10.0), (24 * HOUR, 25.0)],
         steps=[], tol=1, duration=30 * HOUR),
    # 1 GHz with frequency steps at instants that are not on the segment grid, plus a TCXO
    # linear temperature residual
    dict(hz=1_000_000_000, offset=2.0, aging=0.0, turnover=25.0, c1=0.05, c2=0.0, rw=0.0, seed=0,
         segment=100_000_000, initial=12345,
         temp=[(0, 20.0), (20 * NS_PER_S, 30.0)],
         steps=[(1_500_000_123, 10.0), (7_250_000_000, -30.0)], tol=1, duration=20 * NS_PER_S),
    # frequency random walk (transform compared with tolerance)
    dict(hz=19_200_000, offset=1.0, aging=0.0, turnover=25.0, c1=0.0, c2=0.0, rw=0.001,
         seed=0x5EED, segment=NS_PER_S, initial=0, temp=[], steps=[], tol=2, duration=24 * HOUR),
]


def hexf(x):
    return float.hex(x)


def main():
    out = []
    p = out.append
    p("// Generated by tools/refgen/sim_vectors.py. Do not edit.")

    # raw generator outputs
    p("inline constexpr rng_vector k_rng_vectors[] = {")
    for seed, stream in ((0, None), (1, None), (0xC4120005, None), (M64, None), (42, 0), (42, 7),
                         (0xDEADBEEF, 123456789)):
        s = seed if stream is None else derive_seed(seed, stream)
        g = Xoshiro(s)
        outs = ", ".join("0x%016XULL" % g.next() for _ in range(8))
        p("    {0x%016XULL, %s, %dULL, {%s}}," % (seed, "true" if stream is not None else "false",
                                                 stream or 0, outs))
    p("};")

    p("inline constexpr below_vector k_below_vectors[] = {")
    for seed, n in ((7, 1), (7, 2), (7, 10), (99, 1_000_000_007), (99, (1 << 63) + 12345),
                    (5, M64)):
        g = Xoshiro(seed)
        outs = ", ".join("%dULL" % g.below(n) for _ in range(8))
        p("    {%dULL, %dULL, {%s}}," % (seed, n, outs))
    p("};")

    p("inline constexpr uniform_vector k_uniform_vectors[] = {")
    for seed in (3, 2024):
        g = Xoshiro(seed)
        p("    {%dULL, {%s}}," % (seed, ", ".join(hexf(g.uniform01()) for _ in range(8))))
    p("};")

    p("inline constexpr log_vector k_log_vectors[] = {")
    xs = [1.0, 2.0, 0.5, 0.7071067811865476, 1.4142135623730951, 1.4142135623730954, 1e-300,
          2.2250738585072014e-308, 1.7976931348623157e308, 0.1, 3.0, 10.0, 1.0 + 2**-52,
          1.0 - 2**-53, 2**-53, 123456.789, 0.999999]
    g = Xoshiro(11)
    xs += [g.uniform01() + 2**-53 for _ in range(16)]
    for x in xs:
        p("    {%s, %s}," % (hexf(x), hexf(math.log(x))))
    p("};")

    p("inline constexpr normal_vector k_normal_vectors[] = {")
    for seed, mean, sd in ((1, 0.0, 1.0), (77, 10.0, 0.25)):
        g = Xoshiro(seed)
        p("    {%dULL, %s, %s, {%s}}," % (seed, hexf(mean), hexf(sd),
                                         ", ".join(hexf(g.normal(mean, sd)) for _ in range(8))))
    p("};")

    p("inline constexpr exponential_vector k_exponential_vectors[] = {")
    for seed, mean in ((1, 1.0), (500, 2.5e-6)):
        g = Xoshiro(seed)
        p("    {%dULL, %s, {%s}}," % (seed, hexf(mean),
                                     ", ".join(hexf(g.exponential(mean)) for _ in range(8))))
    p("};")

    # oscillator cases
    p("inline constexpr oscillator_case k_oscillator_cases[] = {")
    for c in CASES:
        temp = ", ".join("{%d, %s}" % (t, hexf(v)) for t, v in c["temp"])
        steps = ", ".join("{%d, %s}" % (t, hexf(v)) for t, v in c["steps"])
        p("    {%dULL, %s, %s, %s, %s, %s, %s, %dULL, %d, %dULL, %d, {%s}, %d, {%s}, %d}," % (
            c["hz"], hexf(c["offset"]), hexf(c["aging"]), hexf(c["turnover"]), hexf(c["c1"]),
            hexf(c["c2"]), hexf(c["rw"]), c["seed"], c["segment"], c["initial"], len(c["temp"]),
            temp, len(c["steps"]), steps, c["tol"]))
    p("};")

    p("inline constexpr oscillator_query k_oscillator_queries[] = {")
    g = Xoshiro(0x05C1)
    for i, c in enumerate(CASES):
        osc = Oscillator(c)
        times = {0, 1, c["segment"] - 1, c["segment"], c["segment"] + 1, c["duration"]}
        times |= {t for t, _ in c["steps"]} | {t - 1 for t, _ in c["steps"]}
        times |= {t for t, _ in c["temp"]}
        times |= {g.below(c["duration"]) for _ in range(40)}
        for t in sorted(times):
            exact = osc.ticks_at(t)
            analytic = analytic_ticks(c, t) if c["rw"] == 0.0 else 0.0
            p("    {%d, %d, %dULL, %s}," % (i, t, exact, hexf(analytic)))
    p("};")
    print("\n".join(out))


if __name__ == "__main__":
    main()
