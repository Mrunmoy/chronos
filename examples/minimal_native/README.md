# minimal_native

Minimal Chronos consumer: `sim_counter` + `chronos::timekeeping::timekeeper`.

## Build / run

From the Chronos tree (host-debug preset builds examples by default):

```bash
cmake --preset host-debug && cmake --build --preset host-debug -j$(nproc) --target minimal_native
ctest --test-dir build/host-debug -R minimal_native --output-on-failure
```

## Expected behaviour

Prints `minimal_native: PASS` after advancing 1 s of simulated ticks.

## Evidence class

**compile-tested** (host ctest label `example`). Not physical hardware.
