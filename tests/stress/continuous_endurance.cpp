// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Wall-clock *continuous* endurance: one timekeeper, timer queue and discipline engine for the
// whole campaign (not repeated process restarts). Distinct from tools/ci/run_wall_clock_soak.sh.
//
// Env:
//   CHRONOS_ENDURANCE_SECONDS  campaign length (default 28800 = 8 h)
//   CHRONOS_ENDURANCE_SEED     RNG seed (default 1)
//
// Writes progress lines to stdout; exits 0 on integrity pass, non-zero on invariant failure.

#include "chronos/discipline/discipline.hpp"
#include "chronos/sync/observation.hpp"
#include "chronos/test/manual_counter.hpp"
#include "chronos/timekeeping/timekeeper.hpp"
#include "chronos/timers/timer_queue.hpp"

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace
{

using namespace std::chrono_literals;
using chronos::nanoseconds;
using chronos::errc;
using chronos::frequency_offset;
using chronos::leap_indicator;
using chronos::monotonic_time;
using chronos::realtime_time;
using chronos::sync_state;
using chronos::trust_level;

constexpr uint64_t k_hz = 1'000'000;
constexpr uint32_t k_width = 16; // wraps every ~65.5 ms -> many wraps in an 8 h campaign
constexpr int64_t k_utc0 = 1'767'225'600LL * 1'000'000'000LL;

struct stats
{
    std::atomic<uint64_t> loops{0};
    std::atomic<uint64_t> updates{0};
    std::atomic<uint64_t> wraps_seen{0};
    std::atomic<uint64_t> timer_arms{0};
    std::atomic<uint64_t> timer_cancels{0};
    std::atomic<uint64_t> timer_fires{0};
    std::atomic<uint64_t> freq_adjusts{0};
    std::atomic<uint64_t> realtime_steps{0};
    std::atomic<uint64_t> observations{0};
    std::atomic<uint64_t> holdover_entries{0};
    std::atomic<uint64_t> reader_samples{0};
    std::atomic<uint64_t> mono_violations{0};
    std::atomic<uint64_t> integrity_fails{0};
};

class sink final : public chronos::timers::timer_callback
{
public:
    explicit sink(stats& s) : m_stats(s) {}
    void on_timer(const chronos::timers::expiry_event&) noexcept override
    {
        m_stats.timer_fires.fetch_add(1, std::memory_order_relaxed);
    }

private:
    stats& m_stats;
};

[[nodiscard]] int64_t env_i64(const char* name, int64_t fallback)
{
    const char* s = std::getenv(name);
    if (s == nullptr || *s == '\0')
    {
        return fallback;
    }
    return std::strtoll(s, nullptr, 10);
}

[[nodiscard]] uint64_t env_u64(const char* name, uint64_t fallback)
{
    const char* s = std::getenv(name);
    if (s == nullptr || *s == '\0')
    {
        return fallback;
    }
    return std::strtoull(s, nullptr, 0);
}

} // namespace

int main()
{
    const int64_t seconds = env_i64("CHRONOS_ENDURANCE_SECONDS", 28800);
    const uint64_t seed = env_u64("CHRONOS_ENDURANCE_SEED", 1);
    if (seconds <= 0)
    {
        std::fprintf(stderr, "continuous_endurance: CHRONOS_ENDURANCE_SECONDS must be > 0\n");
        return 2;
    }

    stats st;
    chronos::test::manual_counter counter(k_hz, k_width);
    chronos::core::null_lock lock;
    chronos::timekeeping::timekeeper_config tkc;
    tkc.max_update_interval = 20ms;
    chronos::timekeeping::timekeeper tk(counter, lock, tkc);
    if (tk.init() != errc::ok)
    {
        std::fprintf(stderr, "continuous_endurance: timekeeper init failed\n");
        return 3;
    }
    if (tk.set_realtime(realtime_time{nanoseconds{k_utc0}}) != errc::ok)
    {
        return 3;
    }

    sink cb{st};
    chronos::timers::static_timer_queue<32> queue{lock};
    chronos::timers::timer_handle timers[8]{};
    for (auto& h : timers)
    {
        chronos::timers::timer_config cfg{};
        cfg.callback = &cb;
        const auto r = queue.create(cfg);
        if (!r)
        {
            return 3;
        }
        h = r.value();
    }

    chronos::discipline::timekeeper_clock clock{tk};
    chronos::discipline::discipline_config dcfg;
    dcfg.time_constant_s = 16;
    dcfg.holdover_max_duration = 1h;
    dcfg.holdover_max_error = 500ms;
    chronos::discipline::clock_discipline<2> disc{clock, dcfg};
    chronos::discipline::discipline_engine& de = disc.engine();
    if (de.init() != errc::ok)
    {
        return 3;
    }

    std::atomic<bool> stop{false};
    std::atomic<int64_t> last_reader_mono{INT64_MIN};

    auto reader = [&] {
        int64_t prev_mono = INT64_MIN;
        int64_t prev_raw = INT64_MIN;
        while (!stop.load(std::memory_order_acquire))
        {
            const int64_t mono = tk.monotonic_now().time_since_epoch().count();
            const int64_t raw = tk.raw_monotonic_now().time_since_epoch().count();
            if (prev_mono != INT64_MIN && (mono < prev_mono || raw < prev_raw))
            {
                st.mono_violations.fetch_add(1, std::memory_order_relaxed);
            }
            prev_mono = mono;
            prev_raw = raw;
            last_reader_mono.store(mono, std::memory_order_relaxed);
            st.reader_samples.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::sleep_for(200us);
        }
    };
    std::thread r0(reader);
    std::thread r1(reader);

    const auto t_wall0 = std::chrono::steady_clock::now();
    const auto t_deadline = t_wall0 + std::chrono::seconds{seconds};
    uint64_t last_total = 0;
    uint64_t rng = seed ^ 0x9e3779b97f4a7c15ULL;
    auto next_u = [&]() -> uint64_t {
        rng ^= rng << 7;
        rng ^= rng >> 9;
        return rng;
    };

    int64_t last_mono = INT64_MIN;
    sync_state prev_state = sync_state::uninitialised;
    bool in_outage = false;
    uint64_t phase = 0;

    std::printf("continuous_endurance: start seconds=%lld seed=%llu hz=%llu width=%u\n",
                static_cast<long long>(seconds), static_cast<unsigned long long>(seed),
                static_cast<unsigned long long>(k_hz), k_width);
    std::fflush(stdout);

    while (std::chrono::steady_clock::now() < t_deadline)
    {
        const auto now_wall = std::chrono::steady_clock::now();
        const double elapsed =
            std::chrono::duration<double>(now_wall - t_wall0).count();
        const uint64_t want_ticks = static_cast<uint64_t>(elapsed * static_cast<double>(k_hz));
        if (want_ticks > last_total)
        {
            const uint64_t step = want_ticks - last_total;
            // Feed in chunks under max_update_interval (~20 ms = 20k ticks).
            uint64_t left = step;
            while (left > 0)
            {
                const uint64_t chunk = left > 15'000U ? 15'000U : left;
                counter.advance(chunk);
                tk.update();
                st.updates.fetch_add(1, std::memory_order_relaxed);
                left -= chunk;
            }
            if ((last_total >> k_width) != (want_ticks >> k_width))
            {
                st.wraps_seen.fetch_add(1, std::memory_order_relaxed);
            }
            last_total = want_ticks;
        }

        const int64_t mono = tk.monotonic_now().time_since_epoch().count();
        if (last_mono != INT64_MIN && mono < last_mono)
        {
            st.mono_violations.fetch_add(1, std::memory_order_relaxed);
            st.integrity_fails.fetch_add(1, std::memory_order_relaxed);
        }
        last_mono = mono;

        // Timer create/cancel/reschedule churn on the same queue for the whole campaign.
        const uint64_t pick = next_u() % 8U;
        if ((next_u() & 3U) == 0U)
        {
            (void)queue.cancel(timers[pick]);
            st.timer_cancels.fetch_add(1, std::memory_order_relaxed);
        }
        const nanoseconds delay{static_cast<int64_t>((next_u() % 5'000U) + 100U) * 1000};
        if (queue.arm_after(timers[pick], tk.monotonic_now(), delay) == errc::ok)
        {
            st.timer_arms.fetch_add(1, std::memory_order_relaxed);
        }
        (void)queue.process_expired(tk.monotonic_now(), 16);

        // Frequency adjust + occasional realtime step.
        if ((st.loops.load(std::memory_order_relaxed) % 200U) == 0U)
        {
            const int64_t ppb = static_cast<int64_t>(next_u() % 200'000U) - 100'000;
            if (tk.set_frequency(frequency_offset::from_ppb(ppb)) == errc::ok)
            {
                st.freq_adjusts.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if ((st.loops.load(std::memory_order_relaxed) % 5000U) == 4999U)
        {
            if (tk.step_realtime(nanoseconds{static_cast<int64_t>(next_u() % 2000U) - 1000}) ==
                errc::ok)
            {
                st.realtime_steps.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // Reference present / loss / recovery cycle (~60 s wall present, ~20 s outage).
        phase = static_cast<uint64_t>(elapsed) % 80U;
        const bool want_outage = phase >= 60U;
        if (want_outage != in_outage)
        {
            in_outage = want_outage;
        }
        if (!in_outage && (st.loops.load(std::memory_order_relaxed) % 50U) == 0U)
        {
            chronos::sync::time_observation o{};
            o.source = 1;
            o.kind = chronos::sync::reference_kind::ntp;
            o.trust = trust_level::authenticated;
            o.local = tk.monotonic_now();
            const int64_t noise = static_cast<int64_t>(next_u() % 2000U) - 1000;
            o.reference = realtime_time{nanoseconds{k_utc0 + mono + noise}};
            o.uncertainty = 100us;
            o.stratum = 1;
            o.leap = leap_indicator::none;
            de.on_observation(o);
            st.observations.fetch_add(1, std::memory_order_relaxed);
        }
        (void)de.service();
        const sync_state state = tk.quality().state;
        if (prev_state != sync_state::holdover && state == sync_state::holdover)
        {
            st.holdover_entries.fetch_add(1, std::memory_order_relaxed);
        }
        prev_state = state;

        // Independent time-error check while synchronised/holdover: published max_error must
        // be non-negative (honest bound presence); detailed truth needs a sim oscillator.
        const auto q = tk.quality();
        if ((q.state == sync_state::synchronised || q.state == sync_state::degraded ||
             q.state == sync_state::holdover) &&
            q.max_error.count() < 0)
        {
            st.integrity_fails.fetch_add(1, std::memory_order_relaxed);
        }

        st.loops.fetch_add(1, std::memory_order_relaxed);
        if ((st.loops.load(std::memory_order_relaxed) % 1000U) == 0U)
        {
            const auto elapsed_s =
                std::chrono::duration_cast<std::chrono::seconds>(now_wall - t_wall0).count();
            std::printf(
                "progress t=%llds loops=%llu updates=%llu wraps=%llu arms=%llu fires=%llu "
                "obs=%llu holdover=%llu mono_viol=%llu state=%u\n",
                static_cast<long long>(elapsed_s),
                static_cast<unsigned long long>(st.loops.load()),
                static_cast<unsigned long long>(st.updates.load()),
                static_cast<unsigned long long>(st.wraps_seen.load()),
                static_cast<unsigned long long>(st.timer_arms.load()),
                static_cast<unsigned long long>(st.timer_fires.load()),
                static_cast<unsigned long long>(st.observations.load()),
                static_cast<unsigned long long>(st.holdover_entries.load()),
                static_cast<unsigned long long>(st.mono_violations.load()),
                static_cast<unsigned>(state));
            std::fflush(stdout);
        }

        if (st.mono_violations.load(std::memory_order_relaxed) != 0U ||
            st.integrity_fails.load(std::memory_order_relaxed) != 0U)
        {
            break;
        }
        std::this_thread::sleep_for(1ms);
    }

    stop.store(true, std::memory_order_release);
    r0.join();
    r1.join();

    const auto elapsed_s = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::now() - t_wall0)
                               .count();
    const bool ok = st.mono_violations.load() == 0U && st.integrity_fails.load() == 0U &&
                    elapsed_s + 1 >= seconds; // allow 1s slack on stop
    // If we aborted early due to integrity, ok is false; if we finished the window, require full duration.
    const bool finished = std::chrono::steady_clock::now() >= t_deadline ||
                          (st.mono_violations.load() == 0U && elapsed_s + 1 >= seconds);
    std::printf(
        "continuous_endurance: summary ok=%d finished=%d elapsed_s=%lld loops=%llu updates=%llu "
        "wraps=%llu arms=%llu cancels=%llu fires=%llu freq=%llu steps=%llu obs=%llu "
        "holdover=%llu readers=%llu mono_viol=%llu integrity_fails=%llu\n",
        ok && finished ? 1 : 0, finished ? 1 : 0, static_cast<long long>(elapsed_s),
        static_cast<unsigned long long>(st.loops.load()),
        static_cast<unsigned long long>(st.updates.load()),
        static_cast<unsigned long long>(st.wraps_seen.load()),
        static_cast<unsigned long long>(st.timer_arms.load()),
        static_cast<unsigned long long>(st.timer_cancels.load()),
        static_cast<unsigned long long>(st.timer_fires.load()),
        static_cast<unsigned long long>(st.freq_adjusts.load()),
        static_cast<unsigned long long>(st.realtime_steps.load()),
        static_cast<unsigned long long>(st.observations.load()),
        static_cast<unsigned long long>(st.holdover_entries.load()),
        static_cast<unsigned long long>(st.reader_samples.load()),
        static_cast<unsigned long long>(st.mono_violations.load()),
        static_cast<unsigned long long>(st.integrity_fails.load()));
    std::fflush(stdout);
    return (ok && finished) ? 0 : 1;
}
