# Platform and runtime notes

Distinguishes simulator ports from on-target RTOS runs.
Do not claim silicon latency or stack numbers without measurements on the target.

## Runtime classes

| Class | Meaning | Evidence in this tree |
|---|---|---|
| Host | GCC/Clang native | Unit, sanitizer, stress, package consumer |
| Emulator | QEMU / qemu-user | `arm-qemu-*`, `aarch64-linux` |
| RTOS simulator | FreeRTOS POSIX / ThreadX Linux / Zephyr `native_sim` | Example and integration ports when SDK present |
| Physical silicon | Board MCU/SoC | Not claimed here |

## Hosted vs freestanding

| Build | C++ clock types | Notes |
|---|---|---|
| Hosted | `std::chrono` | Default presets |
| Freestanding core | Chronos chrono shim | Preset `freestanding-core`; no `<chrono>` |
| Host tests / sim | Hosted libstdc++ | `std::chrono`; simulator may allocate |

Supported host qualification compilers in-tree: GCC 13.x and Clang 14+/17 (Nix flake).
AArch64 cross tests under qemu-aarch64. ARM bare-metal: `arm-none-eabi` GCC 12.3 (flake).

### Linker wrapping (compat)

On arm-none-eabi + ARM libstdc++ 13.2, `std::chrono::steady_clock::now` is redirected with
`--wrap` (see `src/compat` and QEMU MPS2 acceptance). Link maps under examples verify the
wrap. Do not enable wrap on hosts that already own the C clock APIs.

## Protocol / daemon interop (when environment allows)

Preserved and documented in `docs/VALIDATION.md`:

| Peer | Role |
|---|---|
| chronyd | NTP client and server interop fixtures |
| NTPsec ntpd | Client of Chronos server |
| linuxptp | PTP interop when enabled |
| FreeRTOS POSIX sim / ThreadX Linux sim / Zephyr `native_sim` | Simulator ports only — not a substitute for silicon |

## Qualification without physical boards

1. Host presets: `./tools/build.sh debug`, `sanitizers`, `tsan`; plus `stress`, `freestanding`
2. QEMU: `./tools/build.sh arm`, `aarch64`
3. Wall-clock continuous endurance / repeated-stress soak on a dedicated host
4. Package consumer via `./tools/build.sh release` (`ctest -L package`)

Document any skipped on-target row as hardware-blocked rather than failed.
