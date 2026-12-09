# freertos_tick

Simulated 1 kHz RTOS tick driving a Chronos timekeeper and timer queue on the **host**.
No FreeRTOS kernel is linked.

## Demonstrated scope

- Periodic tick advancing monotonic time and servicing timers
- Host-side compile and run via `ctest -L example`

## Not demonstrated

- Real FreeRTOS kernel integration (`CHRONOS_FREERTOS_KERNEL_DIR` / `src/adapters/freertos`)
- ISR latency, stack watermarks, or silicon soak

## Evidence class

**compile-tested** (host, simulated). Physical FreeRTOS adapter needs the FreeRTOS kernel tree.
