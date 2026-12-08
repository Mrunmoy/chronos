# Platform and runtime qualification

Status: local engineering. Distinguishes simulator ports from on-target RTOS runs.
**Do not** claim silicon latency/stack numbers without measurements. Avoid boards reserved
by other agents (no Pi 2B/3B+, no STM32/PYNQ conflict).

## C++ runtime and ABI

| Mode | Toolchain | Clock types | Notes |
|---|---|---|---|
| Hosted product (default) | GCC/Clang + libstdc++ (newlib/picolibc on bare metal) | `std::chrono` via `chronos::nanoseconds` aliases | Required for ARM libstdc++ steady_clock wrap |
| Freestanding core | `-ffreestanding` + `CHRONOS_FREESTANDING` | Chronos duration/time_point shim | Preset `freestanding-core`; no `<chrono>` |
| Host tests / sim | Hosted libstdc++ | `std::chrono` | Simulator may allocate |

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
| FreeRTOS POSIX sim / ThreadX Linux sim / Zephyr `native_sim` | **Simulator ports only** — not substitute for silicon |

## Achievable qualification without reserved hardware

Run without claiming Pi/STM32/PYNQ ownership:

1. Host presets: `host-debug`, `asan`, `tsan`, `stress`, `freestanding-core`
2. QEMU: `arm-qemu-mps2*`, `arm-qemu-microbit`, `arm-qemu-vexpress-a9`, `aarch64-linux`
3. Wall-clock continuous endurance / repeated-stress soak on the integration host
4. Package consumer `ctest -L package`

Leave physical boards to the agent or owner that holds them. Document any skipped on-target
row as external/hardware-blocked rather than “failed”.
