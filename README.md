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

Status, evidence and limits: [`docs/CAPABILITIES.md`](docs/CAPABILITIES.md). Architecture and frozen
contracts: [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md).

## Quick start

Nix (optional):

```bash
nix develop -c bash -c 'cmake --preset host-debug && cmake --build --preset host-debug -j$(nproc) && ctest --test-dir build/host-debug --output-on-failure'
```

Without Nix, on Ubuntu 24.04:

```bash
sudo tools/setup/ubuntu.sh
cmake --preset host-debug && cmake --build --preset host-debug -j$(nproc)
ctest --test-dir build/host-debug --output-on-failure
```

Other presets (`clang-debug`, `asan`, `tsan`, `aarch64-linux`, `arm-qemu-mps2`, …) are in
`CMakePresets.json`.

Install and consume:

```bash
cmake --install build/host-debug --prefix /opt/chronos
# find_package(chronos REQUIRED COMPONENTS timekeeping timers)
# target_link_libraries(app PRIVATE chronos::timekeeping chronos::timers)
```

## Licence

MIT — see [`LICENSE`](LICENSE). Third-party notices: [`NOTICE`](NOTICE).
