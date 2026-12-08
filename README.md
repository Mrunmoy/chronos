# Chronos

Portable C++20 timekeeping, timers and clock synchronisation for embedded systems, RTOSes,
application processors and hosts. Freestanding-friendly core: no heap, no exceptions, no RTTI in
library code; modules are independently selectable.

## Modules

| Module | Role |
|---|---|
| `core`, `clocksource`, `clockevent`, `timekeeping` | Time types, counters, system clocks |
| `timers` | Bounded one-shot/periodic queues and tickless glue |
| `calendar`, `rtc` | Civil time, leap seconds, RTC persistence contracts |
| `sync`, `discipline` | Observation contracts, servo, holdover, quality |
| `ntp`, `ptp`, `gnss` | Optional network and GNSS/PPS references |
| `compat` | Native C clock/timer API and newlib/picolibc hooks |
| `sim`, `adapters` | Deterministic simulator; Linux, Cortex-M, FreeRTOS, ThreadX, AArch64 |

## Quick start

See [`docs/QUICK_START.md`](docs/QUICK_START.md) for obtain / configure / build / integrate,
a minimal public-API example, clock domains, clocksource, timers and optional network sync.

```bash
nix develop -c bash -c 'cmake --preset host-debug && cmake --build --preset host-debug -j$(nproc) && ctest --test-dir build/host-debug --output-on-failure'
```

Without Nix (Ubuntu 24.04):

```bash
sudo tools/setup/ubuntu.sh
cmake --preset host-debug && cmake --build --preset host-debug -j$(nproc)
ctest --test-dir build/host-debug --output-on-failure
```

Install and consume:

```bash
cmake --install build/host-debug --prefix /opt/chronos
# find_package(chronos REQUIRED COMPONENTS timekeeping timers)
# target_link_libraries(app PRIVATE chronos::timekeeping chronos::timers)
```

Examples: [`examples/README.md`](examples/README.md). Coverage:
[`docs/example-coverage-matrix.md`](docs/example-coverage-matrix.md).

Status and limits: [`docs/CAPABILITIES.md`](docs/CAPABILITIES.md),
[`docs/LIMITATIONS.md`](docs/LIMITATIONS.md). Architecture: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md).

## Licence

MIT — see [`LICENSE`](LICENSE). Third-party notices: [`NOTICE`](NOTICE).
