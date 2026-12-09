<p align="center">
  <img src="assets/banner.png" alt="Chronos — Keeper of the Time Vortex" width="100%">
</p>

<p align="center">
  <a href="https://github.com/Mrunmoy/chronos/actions/workflows/ci.yml"><img src="https://github.com/Mrunmoy/chronos/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://github.com/Mrunmoy/chronos/releases"><img src="https://img.shields.io/github/v/release/Mrunmoy/chronos?label=release" alt="Release"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-blue" alt="C++20">
  <img src="https://img.shields.io/badge/platforms-host%20%7C%20AArch64%20%7C%20Cortex--M%20%7C%20Cortex--A-informational" alt="Platforms">
  <img src="https://img.shields.io/badge/sanitizers-ASan%20%2B%20UBSan%20%2B%20TSan-brightgreen" alt="Sanitizers">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-green" alt="License: MIT"></a>
</p>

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
./tools/build.sh debug          # host-debug + unit tests
./tools/build.sh sanitizers     # ASan + UBSan
./tools/build.sh all            # debug + sanitizers + tsan + release smoke
```

Without Nix (Ubuntu 24.04):

```bash
sudo tools/setup/ubuntu.sh
./tools/build.sh debug
```

Install and consume:

```bash
./tools/build.sh debug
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
