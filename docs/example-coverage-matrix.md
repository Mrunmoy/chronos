# Example coverage matrix

Evidence classes: **compile-tested** (host `./tools/build.sh examples` / `ctest -L example`),
**emulation-tested** (QEMU/native_sim), **physically-tested** (board silicon — none claimed
in this tree for these examples).

| Area | Example | Targets | Evidence |
|---|---|---|---|
| Minimal native | `examples/minimal_native` | `chronos::timekeeping` | compile-tested |
| HW clocksource (sim) | `examples/hw_clocksource_sim` | `chronos::clocksource`, `timekeeping` | compile-tested |
| Counter extension / rollover | `examples/counter_extender` | `chronos::clocksource` | compile-tested |
| Clock domains | `examples/clock_domains` | `chronos::timekeeping` | compile-tested |
| Timers | `examples/timers_oneshot_periodic` | `chronos::timers` | compile-tested |
| Tickless | `examples/tickless` | `chronos::timers_tickless` | compile-tested |
| Calendar / leap | `examples/calendar_leap` | `chronos::calendar` | compile-tested |
| RTC | `examples/rtc_boot` | `chronos::rtc` | compile-tested (sim RTC) |
| Discipline | `examples/discipline_servo` | `chronos::discipline` | compile-tested |
| Holdover | `examples/holdover` | `chronos::discipline` | compile-tested; full qual = `holdover_qualification` |
| NTP / SNTP | `examples/ntp_sntp` | `chronos::ntp` | compile-tested (codec only; no UDP peer) |
| PTP | `examples/ptp_bmca` | `chronos::ptp` | compile-tested (BMCA compare only) |
| GNSS / PPS | `examples/gnss_pps` | `chronos::gnss` | compile-tested (sim edges) |
| NTS injected | `examples/nts_injected` | `chronos::ntp` | compile-tested (no TLS) |
| C time API | `examples/c_time_api` | `chronos::compat` | compile-tested |
| C++ chrono / sleep | `examples/cpp_chrono_sleep`, `portable_clock` | timekeeping / host libc | compile-tested; portable_clock also emulation-tested (MPS2) |
| Bare-metal | `bare_metal_stub`, `cortex_m_qemu`, `cortex_a_qemu`, `qemu_std_chrono` | adapters / board | stub compile-tested; QEMU emulation-tested |
| FreeRTOS | `examples/freertos_tick` | timekeeping, timers | compile-tested (sim tick); real adapter needs kernel dir |
| ThreadX | `examples/threadx_tick` | timekeeping, timers | compile-tested (sim tick) |
| Zephyr | `examples/zephyr_native_sim` | Zephyr module | emulation-tested when Zephyr SDK present |
| DAQ timestamping | `examples/daq_timestamp` | timekeeping | compile-tested |
| Installed package | `examples/installed_package`, `tools/package_consumer` | exported CMake targets | compile-tested; `./tools/build.sh release` for find_package |

## CI

Host example binaries are built with the default `host-debug` / `host-release` / sanitizer presets
when `CHRONOS_BUILD_EXAMPLES` is on, and registered as ctest label `example`. Workflow
`ci.yml` job `examples` runs `ctest -L example` on `ubuntu-24.04`.
