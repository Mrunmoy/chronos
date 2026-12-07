#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
"""Independent model of the chronos::discipline servo and slewer.

Two models of the algorithm documented in src/discipline/include/chronos/discipline/servo.hpp
and slewer.hpp, written from that description with Python's arbitrary-precision integers:

* ``IntServo``/``IntSlewer`` reproduce the documented fixed-point rules (units ns and
  ppb << 16, round half away from zero) and must agree with the C++ bit for bit;
* ``ExactServo`` runs the same loop in exact rational arithmetic with no rounding at all and
  bounds the quantisation error of the fixed-point implementation.

The input sequence comes from a closed-loop simulation (oscillator error, seeded noise,
dense and sparse update intervals, held integrals, a step, an out-of-order sample and a
frequency clamp), so it exercises every branch. Regenerate with:

    python3 tools/refgen/discipline_servo_model.py > src/discipline/tests/discipline_vectors.inc
"""
import random
import sys
from fractions import Fraction

SEED = 0xD15C1
NS = 10**9
SCALE = 1 << 16
MAX_OFFSET = 1 << 46
MAX_SPAN = (1 << 24) * 10**6
INT64_MAX = 2**63 - 1
INT64_MIN = -(2**63)


def sat(v: int) -> int:
    return max(INT64_MIN, min(INT64_MAX, v))


def div_nearest(n: int, d: int) -> int:
    """round(n / d), halves away from zero, saturated to int64 (d > 0)."""
    q, r = divmod(abs(n), d)
    if r >= d - r:
        q += 1
    return sat(-q if n < 0 else q)


def clamp(v: int, lim: int) -> int:
    return max(-lim, min(lim, v))


# ── fixed-point servo ──────────────────────────────────────────────────────────


def integral_step(offset: int, mu: int, tau_s: int) -> int:
    if mu <= tau_s * NS:
        return div_nearest(offset * mu * SCALE, 4 * NS * tau_s * tau_s)
    mu = min(mu, 1 << 60)
    return div_nearest(offset * NS * SCALE, 4 * mu)


def fit_slope(locals_, offsets) -> int:
    n = len(locals_)
    xs = [(t - locals_[0]) // 10**6 for t in locals_]
    ys = [o - offsets[0] for o in offsets]
    sx, sy = sum(xs), sum(ys)
    sxx = sum(x * x for x in xs)
    sxy = sum(x * y for x, y in zip(xs, ys))
    den = n * sxx - sx * sx
    if den <= 0:
        return 0
    return div_nearest((n * sxy - sx * sy) * 1000 * SCALE, den)


def thin_index(buf) -> int:
    """Interior sample with the closest neighbours (first on ties); newest if none."""
    gaps = [(buf[i + 1][0] - buf[i - 1][0], i) for i in range(1, len(buf) - 1)]
    return min(gaps)[1] if gaps else len(buf) - 1


class IntServo:
    def __init__(self, tau_s, max_freq, samples, min_span):
        self.tau, self.max, self.samples, self.min_span = tau_s, max_freq, samples, min_span
        self.reset(0, False)

    def reset(self, f, known):
        self.freq = clamp(f, self.max)
        self.tracking = known
        self.has_last = False
        self.buf = []

    def notify_step(self):
        self.has_last = False
        self.buf = []

    def update(self, local, offset, hold):
        offset = clamp(offset, MAX_OFFSET)
        if not self.tracking:
            if self.buf and local <= self.buf[-1][0]:
                return ("ignored", self.freq, 0)
            if len(self.buf) == self.samples:
                self.buf.pop(thin_index(self.buf))
            self.buf.append((local, offset))
            while len(self.buf) > 1 and local - self.buf[0][0] > MAX_SPAN:
                self.buf.pop(0)
            if len(self.buf) < self.samples or local - self.buf[0][0] < self.min_span:
                return ("collected", self.freq, 0)
            slope = fit_slope([b[0] for b in self.buf], [b[1] for b in self.buf])
            self.freq = clamp(sat(self.freq + slope), self.max)
            self.tracking, self.has_last, self.last, self.buf = True, True, local, []
            return ("acquired", self.freq, offset)
        if self.has_last and local <= self.last:
            return ("ignored", self.freq, 0)
        if self.has_last and not hold:
            self.freq = clamp(sat(self.freq + integral_step(offset, local - self.last, self.tau)),
                              self.max)
        self.last, self.has_last = local, True
        return ("updated", self.freq, offset)


class ExactServo:
    """Same loop, exact rationals, no rounding (frequency in ppb << 16 as a Fraction)."""

    def __init__(self, tau_s, max_freq, samples, min_span):
        self.tau, self.max, self.samples, self.min_span = tau_s, max_freq, samples, min_span
        self.freq, self.tracking, self.has_last, self.buf = Fraction(0), False, False, []

    def notify_step(self):
        self.has_last, self.buf = False, []

    def update(self, local, offset, hold):
        if not self.tracking:
            if self.buf and local <= self.buf[-1][0]:
                return
            if len(self.buf) == self.samples:
                self.buf.pop(thin_index(self.buf))
            self.buf.append((local, offset))
            if len(self.buf) < self.samples or local - self.buf[0][0] < self.min_span:
                return
            n = len(self.buf)
            xs = [Fraction(t - self.buf[0][0], 10**6) for t, _ in self.buf]
            ys = [Fraction(o - self.buf[0][1]) for _, o in self.buf]
            mx, my = sum(xs) / n, sum(ys) / n
            slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs)
            self.freq = max(-self.max, min(self.max, self.freq + slope * 1000 * SCALE))
            self.tracking, self.has_last, self.last, self.buf = True, True, local, []
            return
        if self.has_last and local <= self.last:
            return
        if self.has_last and not hold:
            mu = local - self.last
            if mu <= self.tau * NS:
                step = Fraction(offset * mu * SCALE, 4 * NS * self.tau * self.tau)
            else:
                step = Fraction(offset * NS * SCALE, 4 * mu)
            self.freq = max(-self.max, min(self.max, self.freq + step))
        self.last, self.has_last = local, True


# ── fixed-point slewer ─────────────────────────────────────────────────────────


class IntSlewer:
    MAX_PENDING = 1 << 46

    def __init__(self, tau_s, max_slew, clock_max):
        self.tau, self.max_slew, self.clock_max = tau_s, max_slew, clock_max
        self.reset(0, 0)

    def reset(self, now, base):
        self.base, self.req, self.rate = base, 0, 0
        self.start, self.pending, self.applied, self.stop = now, 0, 0, INT64_MAX
        self.pstart, self.papplied, self.prate = now, 0, 0
        self.saturated = False

    @staticmethod
    def removed(rate, dt):
        return div_nearest(rate * dt, NS)

    def pending_sub_at(self, t):
        return self.pending - self.removed(self.rate, t - self.start)

    def applied_sub_at(self, t):
        if t >= self.start:
            return self.applied + self.removed(self.rate, t - self.start)
        return self.papplied + self.removed(self.prate, t - self.pstart)

    def pending_at(self, t):
        return div_nearest(self.pending_sub_at(t), SCALE)

    def applied_at(self, t):
        return div_nearest(self.applied_sub_at(t), SCALE)

    def limits(self):
        total = clamp(self.base + self.req, self.clock_max)
        eff = total - self.base
        if eff != self.req:
            self.saturated = True
        self.rate = eff
        if eff == 0:
            self.stop = INT64_MAX
            return
        sgn = lambda v: (v > 0) - (v < 0)
        if sgn(self.pending) != sgn(eff):
            self.stop = self.start
            return
        d = -((-abs(self.pending) * NS) // abs(eff))  # ceil
        self.stop = INT64_MAX if self.start + d > INT64_MAX else self.start + d

    def segment(self, now, pending):
        applied = self.applied_sub_at(now)
        if now != self.start:
            self.pstart, self.papplied, self.prate = self.start, self.applied, self.rate
        self.start, self.pending, self.applied = now, pending, applied
        self.limits()

    def set_base(self, now, base):
        if base == self.base:
            return
        p = self.pending_sub_at(now)
        self.base = base
        self.segment(now, p)

    def set_pending(self, now, phase, at_max):
        p = clamp(phase, self.MAX_PENDING) * SCALE
        if at_max:
            self.req = ((p > 0) - (p < 0)) * self.max_slew
        else:
            want = div_nearest(p, self.tau)
            self.req = clamp(want, self.max_slew)
            if self.req != want:
                self.saturated = True
        self.segment(now, p)

    def settle(self, now):
        if self.rate != 0 and now >= self.stop:
            self.req = 0
            self.segment(now, self.pending_sub_at(now))


# ── input generation (closed loop around the integer model) ────────────────────


def servo_sequence(rng):
    tau, maxf, samples, span = 16, 500_000 * SCALE, 4, 8 * NS
    servo = IntServo(tau, maxf, samples, span)
    exact = ExactServo(tau, maxf, samples, span)
    true_ppb = Fraction(73_456, 1)  # oscillator runs fast/slow by this much uncorrected
    phase = Fraction(1_234_567)     # reference minus local, ns
    t = 10 * NS
    ops, worst = [], Fraction(0)
    pending = 0
    for k in range(260):
        if k == 40:
            mu = 64 * NS  # sparse updates (mu > tau): FLL branch
        elif k == 120:
            mu = NS // 2
        elif k < 40:
            mu = NS
        dt = mu + (rng.randint(-1000, 1000) if k % 7 == 0 else 0)
        # Ideal slewer: proportional rate pending/tau, limited to 500 ppm, until used up.
        rate = max(-500_000, min(500_000, Fraction(pending, tau)))  # ppb
        applied = rate * dt / NS
        if pending and abs(applied) > abs(pending):
            applied = Fraction(pending)
        freq_ppb = Fraction(servo.freq, SCALE)
        phase += (true_ppb - freq_ppb) * dt / NS - applied
        t += dt
        noise = rng.gauss(0, 2000) if k > 150 else rng.gauss(0, 50)
        offset = int(phase + int(noise))
        hold = (k % 23 == 5)
        if k == 200:
            ops.append(("S",))
            servo.notify_step()
            exact.notify_step()
            phase = Fraction(int(noise))
            offset = int(phase)
        if k == 210:
            offset = 3 * (1 << 46)  # clamped input, drives the frequency clamp
        if k == 211:
            ops.append(("U", t - 5 * NS, 0, False))  # out of order: ignored
            servo.update(t - 5 * NS, 0, False)
            exact.update(t - 5 * NS, 0, False)
        action, freq, ph = servo.update(t, offset, hold)
        exact.update(t, offset, hold)
        ops.append(("U", t, offset, hold))
        if k < 209 and exact.tracking:
            worst = max(worst, abs(exact.freq - freq))
        pending = ph if action in ("acquired", "updated") else pending
        if k == 210:
            phase = Fraction(0)
            pending = 0
    return (tau, maxf, samples, span), ops, worst


def replay_servo(cfg, ops):
    servo = IntServo(*cfg)
    out = []
    for op in ops:
        if op[0] == "S":
            servo.notify_step()
            out.append(None)
        else:
            out.append(servo.update(op[1], op[2], op[3]))
    return out


def slewer_sequence(rng):
    tau, max_slew, clock_max = 16, 500_000 * SCALE, 600_000 * SCALE
    s = IntSlewer(tau, max_slew, clock_max)
    now = 1000 * NS
    s.reset(now, 12_345 * SCALE)
    ops = [("R", now, 12_345 * SCALE)]
    for k in range(400):
        now += rng.choice([NS // 3, NS, 2 * NS, 7 * NS + 13])
        r = rng.random()
        if r < 0.15:
            ph = rng.choice([rng.randint(-2_000_000, 2_000_000), rng.randint(-200, 200),
                             rng.randint(-10**10, 10**10)])
            at_max = rng.random() < 0.2
            ops.append(("P", now, ph, at_max))
            s.set_pending(now, ph, at_max)
        elif r < 0.25:
            base = rng.choice([rng.randint(-300_000, 300_000), 590_000, -590_000]) * SCALE \
                + rng.randint(0, SCALE - 1)
            ops.append(("B", now, base))
            s.set_base(now, base)
        else:
            ops.append(("T", now))
            s.settle(now)
        q = now - rng.randint(0, 3 * NS)
        ops[-1] = ops[-1] + ((q, s.pending_at(now), s.applied_at(now), s.applied_at(q),
                              s.base + s.rate, s.stop if s.stop != INT64_MAX else -1),)
    return (tau, max_slew, clock_max), ops


def main() -> None:
    rng = random.Random(SEED)
    cfg, ops, worst = servo_sequence(rng)
    outs = replay_servo(cfg, ops)
    # Fixed point quantises the fit abscissa to whole ms (relative slope error <= 1 ms / span)
    # and rounds each integral step to 0.5 LSB; together that must stay below 0.01 ppb.
    assert worst < SCALE // 100, float(worst)
    w = sys.stdout.write
    w("// Generated by tools/refgen/discipline_servo_model.py (seed 0x%X). Do not edit.\n" % SEED)
    w("// Fixed-point vs exact-rational servo: max |frequency difference| %.1f LSB = %.5f ppb"
      " over the tracking phase.\n" % (float(worst), float(worst) / SCALE))
    w("inline constexpr servo_config k_vector_servo_config{%d, frequency_offset{%d}, %d, "
      "nanoseconds{%d}};\n" % cfg)
    w("// {op, local, offset, hold, action, frequency, phase}; op 'S' = notify_step\n")
    w("inline constexpr servo_vector k_servo_vectors[] = {\n")
    for op, out in zip(ops, outs):
        if op[0] == "S":
            w("    {'S', 0, 0, false, servo_action::ignored, 0, 0},\n")
        else:
            w("    {'U', %d, %d, %s, servo_action::%s, %d, %d},\n"
              % (op[1], op[2], "true" if op[3] else "false", out[0], out[1], out[2]))
    w("};\n\n")
    scfg, sops = slewer_sequence(rng)
    w("inline constexpr slewer_config k_vector_slewer_config{%d, frequency_offset{%d}, "
      "frequency_offset{%d}};\n" % scfg)
    w("// {op, now, arg, at_max, query, pending(now), applied(now), applied(query), output,"
      " stop or -1}; op R=reset(base) P=set_pending B=set_base T=settle\n")
    w("inline constexpr slewer_vector k_slewer_vectors[] = {\n")
    for op in sops:
        if op[0] == "R":
            w("    {'R', %d, %d, false, 0, 0, 0, 0, 0, 0},\n" % (op[1], op[2]))
            continue
        res = op[-1]
        arg = op[2] if op[0] in "PB" else 0
        at_max = "true" if (op[0] == "P" and op[3]) else "false"
        w("    {'%s', %d, %d, %s, %d, %d, %d, %d, %d, %d},\n"
          % (op[0], op[1], arg, at_max, res[0], res[1], res[2], res[3], res[4], res[5]))
    w("};\n")


if __name__ == "__main__":
    main()
