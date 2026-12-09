# Chronos Quick Start

Obtain, configure, build, and integrate Chronos as a CMake package. For module roles see
[`README.md`](../README.md). Limits: [`LIMITATIONS.md`](LIMITATIONS.md).

## Obtain

```bash
git clone <chronos-repo> chronos && cd chronos
# Optional: nix develop
```

## Configure and build (host)

Use the Charon-style convenience script (preferred):

```bash
./tools/build.sh debug          # host-debug configure, build, unit tests
./tools/build.sh sanitizers     # ASan + UBSan (asan preset)
./tools/build.sh tsan           # ThreadSanitizer
./tools/build.sh examples       # host examples (ctest -L example)
./tools/build.sh all            # debug + sanitizers + tsan + release package smoke
```

`./tools/build.sh --help` lists every command (`clang`, `release`, `freestanding`,
`aarch64`, `arm`, `format`, `clean`, …).

Ubuntu without Nix: `sudo tools/setup/ubuntu.sh`, then the same `./tools/build.sh` commands.

## Small working example

```cpp
#include <chronos/clocksource/clocksource.hpp>
#include <chronos/timekeeping/timekeeper.hpp>
#include <cstdio>

class counter final : public chronos::clocksource::clocksource {
public:
    explicit counter(uint64_t hz) { m_info.frequency_hz = hz; m_info.width_bits = 32; }
    uint64_t read() const noexcept override { return m_ticks; }
    const chronos::clocksource::clocksource_info& info() const noexcept override { return m_info; }
    uint64_t m_ticks{0};
private:
    chronos::clocksource::clocksource_info m_info{};
};

int main() {
    counter c(1'000'000);
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(c, lock);
    if (tk.init() != chronos::errc::ok) return 1;
    c.m_ticks = 1'000'000; // 1 s
    std::printf("mono_ns=%lld\n",
                static_cast<long long>(tk.monotonic_now().time_since_epoch().count()));
}
```

Build against an in-tree build directory, or install and `find_package`:

```bash
./tools/build.sh debug
cmake --install build/host-debug --prefix /opt/chronos
# find_package(chronos REQUIRED COMPONENTS timekeeping)
# target_link_libraries(app PRIVATE chronos::timekeeping)
```

## Clock domains

One clocksource feeds a `timekeeper`. Call `set_realtime()` to establish the realtime domain;
monotonic and realtime then advance together under frequency discipline. See
`examples/clock_domains`.

## Clocksource

Implement `chronos::clocksource::clocksource` (`read()` + `info()`). Narrow counters: use
`software_extender` / `overflow_extender` (`examples/counter_extender`).

## Timers

`chronos::timers::static_timer_queue<N>` — arm one-shot/periodic deadlines with injected time;
pair with `chronos::timers::sync_realtime` for tickless idle (`examples/timers_oneshot_periodic`,
`examples/tickless`).

## Optional network sync

Wire NTP/SNTP/PTP/GNSS producers into `chronos::discipline::clock_discipline` via
`sync::observation_sink`. Codec-only and BMCA examples: `examples/ntp_sntp`, `examples/ptp_bmca`.
NTS-KE needs an integrator TLS `secure_stream` (`examples/nts_injected`).
