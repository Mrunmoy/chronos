# Chronos examples

Independently buildable host examples (and existing QEMU/Zephyr demos). Built with
`CHRONOS_BUILD_EXAMPLES=ON` (default for top-level presets).

```bash
cmake --preset host-debug && cmake --build --preset host-debug -j$(nproc)
ctest --test-dir build/host-debug -L example --output-on-failure
```

Each example directory has its own `README.md` with expected behaviour and evidence class
(**compile-tested** / **emulation-tested** / **physically-tested**).

Shared helper: `common/example_counter.hpp` (simulated clocksource).

Coverage matrix: [`docs/example-coverage-matrix.md`](../docs/example-coverage-matrix.md).
Quick start: [`docs/QUICK_START.md`](../docs/QUICK_START.md).
