// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
// Host stand-in for bare-metal bring-up; QEMU firmware lives in cortex_* / qemu_std_chrono.

#include "example_counter.hpp"

#include <chronos/timekeeping/timekeeper.hpp>

#include <cstdio>

int main()
{
    chronos::examples::sim_counter counter(1'000'000, 24);
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper tk(counter, lock);
    const bool ok = tk.init() == chronos::errc::ok;
    std::printf("bare_metal_stub: init=%d (see examples/cortex_m_qemu for QEMU)\n",
                static_cast<int>(ok));
    std::printf("bare_metal_stub: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
