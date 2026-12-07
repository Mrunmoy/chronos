# Cortex-A microkernel timekeeping split (sketch)

Status: design only. No Elysium / other-repo edits. Does not claim silicon evidence.

Recorded against tip on `local/integration`. Requirements: CHR-PLT-001/002, mission §21.

## Goal

On Cortex-A (A9 QEMU today; later silicon), keep Chronos usable when a microkernel
separates a privileged timekeeping core from user-space sync/protocol servers — without
pulling NTP/PTP/GNSS into the kernel image.

## Process / trust boundaries

| Role | Address space | Chronos modules | Owns |
|---|---|---|---|
| Kernel time core | privileged | `core`, `clocksource`, `clockevent`, `timekeeping`, (optional) `timers` / tickless glue | Hardware counter + IRQ; publishes monotonic / boottime / raw; applies bounded frequency adjust and realtime step from a verified channel |
| Clock / sync server | user | `sync`, `discipline`, `rtc` | Observation selection, servo, holdover, RTC write-back policy; never programs the counter directly |
| Protocol servers | user | `ntp`, `ptp`, `gnss` (as needed) | Wire formats, peer state, transport; emit `time_observation` only |
| Compat / apps | user | `compat` (optional) | POSIX / `std::chrono` over the published clocks |

Untrusted inputs (packets, NMEA, PPS metadata) stay in user space. The kernel core accepts
only: (1) IRQ/tick from the adapter, (2) a narrow IPC/capability for `set_frequency` /
`step_realtime` / quality updates with policy already applied by the sync server.

## Publication model

- Kernel publishes clock state through the existing seqlock / reader path (`try_now`,
  domain-tagged time points). Readers in other processes map a read-only page or call a
  syscall that copies one seqlock snapshot — same invariants as in-process readers.
- `clock_quality` (state, trust, stratum, max/est error) is published with the same
  generation rules; user sync owns updates; kernel rejects upgrades that violate
  `never upgrades trust beyond the reference limit`.
- Monotonic must remain non-decreasing across IPC loss: if the sync server dies, kernel
  holds last frequency and enters holdover quality locally (or marks unsynchronised) without
  stepping monotonic.

## IRQ and locks (A9 today → microkernel later)

Current QEMU vexpress-A9 evidence (in-tree adapter): global timer PPI via GIC + VBAR,
`cpsr_irq_lock` (cpsid/cpsie), VFP enable before hard-float. In a microkernel:

- Only the kernel time core attaches the timer PPI / private timer.
- User servers never mask IRQs for Chronos; they wait on IPC or a notification object the
  kernel signals after `clockevent` expiry or after a published quality change.
- `set_handler` removal races (CHR-CE-004) stay inside the kernel adapter; user code sees
  cancellable waits, not raw handler pointers.

## IPC contracts (sketch)

Minimal messages (names illustrative):

1. `tk_get_snapshot` → monotonic, realtime, tai?, quality, freq ppb
2. `tk_set_frequency(ppb)` → `ok` / `out_of_range` (kernel enforces `max_frequency_adjust_ppm`)
3. `tk_step_realtime(delta, policy_token)` → `ok` / `rejected`
4. `tk_set_quality(clock_quality)` → `ok` / `invalid_argument`
5. `ce_arm(abs_mono_ns)` / `ce_cancel` for optional user timers that the kernel programs on
   the clockevent (or user uses kernel timers instead)

No packet buffers cross into the kernel time core.

## Mapping to Chronos build profiles

- Kernel image: `CHRONOS_PROFILE=minimal` (+ adapters for the SoC), `CHRONOS_API_MODE=native`.
- Sync server: `standalone` or `networked` without linking the bare-metal adapter.
- Protocol servers: `networked` / `precision` as separate binaries.
- Hybrid/standard compat stays in app or a libc-shim server, not in the kernel.

## Out of scope for this sketch

- Editing Elysium or any other RTOS tree
- Choosing a concrete IPC ABI or capability system
- Silicon latency / stack watermarks
- Multicore cross-core writers (unsupported)

## Next implementation steps (when scheduled)

1. Extract a header-only “snapshot” POD matching seqlock published fields for cross-process copy.
2. Add a host test that runs timekeeper in one thread and discipline in another over a fake IPC
   queue (still one process) to lock the message shapes.
3. Only then wire a real microkernel port in-tree under `src/adapters/…`.
