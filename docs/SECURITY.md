# Chronos security and trust model

Status: living document for mission §23 / §25. Not a third-party audit.
Recorded: 2026-12-08 Australia/Sydney.

## What Chronos is trusted for

Chronos produces and steers **time and frequency** for an integrator's system:
monotonic and realtime clocks, timer deadlines, and protocol clients/servers
(NTP, PTP, GNSS/PPS) that feed the discipline loop.

It does **not** implement TLS, NTS-KE, certificate validation, or OS process
isolation. Crypto for MACs and NTS AEAD is **injected** by the integrator.

## Trust boundaries

| Boundary | Trust assumption | Failure if wrong |
|---|---|---|
| Clocksource hardware / firmware | Counter is free-running at the declared rate within tolerance | Monotonic skew; false timer deadlines |
| Writer lock | Integrator serialises all timekeeper mutators | Torn snapshots; non-monotonic reads |
| Network peers (NTP/PTP) | Untrusted by default; on-wire checks + selection limit damage | Wrong realtime if all peers collude or are MitM'd without auth |
| MAC / NTS AEAD providers | Correct, constant-time enough for the threat model | Forged timestamps accepted |
| NTS-KE / TLS (out of tree) | Integrator exports keys only after a trusted KE | Cookie/key compromise → NTS forgery |
| Leap / TAI tables | Compiled-in IANA data; expired tables are reported, not guessed | Civil-time conversion error after expiry |
| Simulation / host tests | Not a substitute for on-target adversarial testing | False confidence |

## What incorrect time breaks downstream

- **TLS / NTS-KE certificate validity windows** — false realtime can accept
  expired certs or reject valid ones (integrator KE stack).
- **Logging and audit trails** — wrong timestamps undermine forensics.
- **Scheduling and control loops** — wrong monotonic or deadline fire times
  can violate rate limits or sequence assumptions.
- **Protocol security** — without MAC/NTS, NTP/PTP are forgeable; Chronos
  exposes hooks but does not invent trust.

## Adversarial surface (in-tree)

- Packet parsers (NTP, PTP, NMEA, NTS extension fields): fuzzed; reject
  malformed input; no dynamic allocation on the parse path in production
  modules.
- Timer / clockevent handler removal races: covered by unit and TSan tests
  on Linux; A9 IRQ path acknowledges GIC then calls the clockevent.
- Cookie stores and AEAD: capacity limits; authentication failure → reject.

## `clock_quality`: sync state vs trust (product decision)

Per CHR-SEC-004 / `core/status.hpp`, **synchronisation state** and **trust** are
independent fields:

| Field | Meaning in holdover |
|---|---|
| `state == holdover` | Live reference lost; free-running on the last frequency estimate; `max_error` grows |
| `trust` | Still the trust class of the **last accepted** reference (e.g. `authenticated`) |
| After holdover expiry (`unsynchronised`) | `trust` becomes `untrusted`; stratum 16 |

Integrators that need “no live lock ⇒ do not treat time as authenticated” must
key off `state` (and `max_error`), not assume holdover clears `trust`.

## Domain composition overflow

`now()` / `try_now()` / `tai_now()` return `errc::overflow` when mono+offset
would exceed int64. Bare `realtime_now()` / `boottime_now()` / `to_realtime()`
**saturate** at ±int64 max (they cannot return an error code).

## Explicit non-goals

- Replacing a secure NTP/NTS deployment's KE and certificate story.
- Hard real-time WCET claims from QEMU.
- Protecting against a fully compromised integrator (malicious AEAD, lying
  clocksource).

## Follow-ups

- Target interrupt-latency and stack watermarks on real silicon.
- Optional: third-party adversarial sign-off beyond the engineering review
  recorded in `~/chronos-recovery/adversarial-review.md`.
