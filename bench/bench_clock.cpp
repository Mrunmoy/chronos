// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Clock read path: exact and multiply-shift tick conversion, uncontended seqlock reads and
// timekeeper reads on a synthetic counter (a plain incrementing integer, so the figures exclude
// hardware register access). Single thread; see bench_harness.hpp for the method.

#include "bench_harness.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/core/seqlock.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include <cstdint>

namespace
{

using namespace chronos;

class synthetic_counter final : public clocksource::clocksource
{
public:
    synthetic_counter()
    {
        m_info.frequency_hz = 24'000'000;
        m_info.width_bits = 32;
    }
    [[nodiscard]] uint64_t read() const noexcept override
    {
        m_value += 7U; // ~290 ns of 24 MHz counter per call
        return m_value & 0xFFFF'FFFFU;
    }
    [[nodiscard]] const ::chronos::clocksource::clocksource_info& info() const noexcept override
    {
        return m_info;
    }

private:
    mutable uint64_t m_value{0};
    ::chronos::clocksource::clocksource_info m_info{};
};

struct snapshot
{
    uint64_t base_ns;
    uint64_t cycle_last;
    uint64_t mult;
    uint32_t shift;
    uint32_t generation;
};

} // namespace

int main(int argc, char** argv)
{
    bench::runner r{argc, argv, "Clock read path"};

    r.run("core::ticks_to_ns (exact, 24 MHz)", [](unsigned long long i) {
        bench::do_not_optimize(core::ticks_to_ns(i * 977U, 24'000'000).value());
    });
    const auto sc = core::compute_scale(24'000'000, 1'000'000'000, 48'000'000, 500).value();
    r.run("core::apply_scale (multiply-shift)", [&](unsigned long long i) {
        bench::do_not_optimize(core::apply_scale(i * 977U, sc.mult, sc.shift, sc.max_input));
    });

    core::seqlock<snapshot> sl{snapshot{1, 2, 3, 4, 5}};
    r.run("core::seqlock<32 B>::read (uncontended)", [&](unsigned long long) {
        bench::do_not_optimize(sl.read());
    });
    r.run("core::seqlock<32 B>::try_read(4)", [&](unsigned long long) {
        snapshot s{};
        bench::do_not_optimize(sl.try_read(s, 4));
        bench::do_not_optimize(s);
    });
    r.run("core::seqlock<32 B>::write", [&](unsigned long long i) {
        sl.write(snapshot{i, i, 3, 4, 5});
    });

    synthetic_counter counter;
    core::null_lock lock;
    timekeeping::timekeeper tk{counter, lock};
    if (tk.init() != errc::ok)
    {
        return 1;
    }
    r.run("timekeeper::monotonic_now", [&](unsigned long long) {
        bench::do_not_optimize(tk.monotonic_now());
    });
    r.run("timekeeper::realtime_now", [&](unsigned long long) {
        bench::do_not_optimize(tk.realtime_now());
    });
    r.run("timekeeper::now(clock_id::tai)", [&](unsigned long long) {
        bench::do_not_optimize(tk.now(clock_id::tai).has_value());
    });
    r.run("timekeeper::try_now(monotonic, 4)", [&](unsigned long long) {
        bench::do_not_optimize(tk.try_now(clock_id::monotonic, 4).has_value());
    });
    r.run("timekeeper::update", [&](unsigned long long) { tk.update(); });
    r.run("timekeeper::ticks_for(now + 5 ms)", [&](unsigned long long) {
        bench::do_not_optimize(tk.ticks_for(tk.monotonic_now() + std::chrono::milliseconds{5}).value);
    });
    std::printf("\nsizeof(timekeeper) = %zu bytes\n", sizeof(timekeeping::timekeeper));
    return 0;
}
