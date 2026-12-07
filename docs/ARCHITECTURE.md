# Chronos architecture and shared contracts

## Module graph

```mermaid
graph TD
  core --> clocksource
  core --> clockevent
  clocksource --> timekeeping
  core --> timers
  core --> calendar
  calendar --> rtc
  core --> sync
  sync --> discipline
  timekeeping --> discipline
  sync --> ntp
  calendar --> ntp
  sync --> ptp
  sync --> gnss
  calendar --> gnss
  timekeeping --> compat
  timers --> compat
  calendar --> compat
  sync --> sim
  clocksource --> sim
  clockevent --> sim
  timekeeping --> adapters
```

Dependencies point one way. Protocol modules (`ntp`, `ptp`, `gnss`) never depend on
`timekeeping`; they read local time through `core::clock_reader` and report
`sync::time_observation`s to a `sync::observation_sink`. Only `discipline` applies corrections to
a clock.

## Contracts owned by the principal architect

Changes to these headers go through integration review; workstreams extend them only by
agreement.

| Contract | Header | Key rules |
|---|---|---|
| Errors | `core/error.hpp` | `errc` (0 ok, negative errors), `result<T>` |
| Units and domains | `core/time.hpp` | int64 ns; domain-tagged `time_point`s do not mix; `ticks` belong to one counter |
| Fixed-point frequency | `core/time.hpp` | `frequency_offset` = ppb << 16 |
| Rounding | `core/time.hpp` | explicit `rounding`; alarms round `up` (never early) |
| 128-bit math | `core/u128.hpp` | portable path always available and tested |
| Scaling | `core/arithmetic.hpp` | mult/shift with declared max input and adjustment headroom |
| Publication | `core/seqlock.hpp` | single writer; source samples taken after `write_begin()` |
| Writer locking | `core/lock.hpp` | injected; Chronos never picks the mechanism |
| Quality/trust | `core/status.hpp` | `sync_state`, `trust_level`, `leap_indicator`, `clock_quality` |
| Local time view | `core/clock_reader.hpp` | read-only interface given to protocol modules |
| Counter | `clocksource/clocksource.hpp` | `read()` returns up-counting masked value; non-blocking, any context |
| Wrap extension | `clocksource/counter_extender.hpp` | explicit max observation interval; no claim to recover lost periods |
| Alarm | `clockevent/clockevent.hpp` | absolute deadline in paired counter ticks; past deadlines fire immediately; handler in ISR context |
| Observations | `sync/observation.hpp` | local monotonic instant + reference UTC + explicit error bounds |
| Transport | `sync/transport.hpp` | copy-on-send, exactly-once completion, bounded queues, detach-then-destroy |

## Clock semantics

| Clock | Definition | May step | Discipline |
|---|---|---|---|
| `raw_monotonic` | counter × nominal rate | never | never |
| `monotonic` | counter × adjusted rate | never | frequency/slew only |
| `boottime` | monotonic + suspended time | never | as monotonic |
| `realtime` | monotonic + `offs_real` | yes (policy) | steps and slew |
| `tai` | realtime + TAI−UTC | with realtime | requires a known offset |

Realtime starts at the Unix epoch with `sync_state::uninitialised` until a reference or RTC sets
it. The quality record says whether it can be trusted; Chronos never upgrades trust on its own.

## Execution model

Chronos owns no threads and no scheduler. Integrators call:

- `timekeeper::update()` at least every `max_update_interval` (tick, clockevent or idle hook);
- timer processing from their event loop using the next-deadline query;
- protocol `service()`/receive entry points from their network context.

Interrupt context is limited to clockevent handlers, counter-overflow hooks and `try_*` readers.
