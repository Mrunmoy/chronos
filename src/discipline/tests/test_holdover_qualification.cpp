// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>
//
// Accelerated deterministic holdover qualification (not a wall-clock 8 h campaign).
// Independent oscillator model: compare true realtime error against the published
// clock_quality uncertainty contract (discipline.hpp).
// Requires the intended state transitions before PASS:
//   synchronised -> holdover -> unsynchronised (expiry) -> synchronised (recovery).

#include "chronos/discipline/discipline.hpp"
#include "sim_bench.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace chronos::discipline
{
namespace
{

using namespace std::chrono_literals;
using test::k_ns;
using test::sim_bench;

struct transition_log
{
    std::vector<sync_state> states;

    void note(sync_state s)
    {
        if (states.empty() || states.back() != s)
        {
            states.push_back(s);
        }
    }

    [[nodiscard]] bool saw_sequence() const
    {
        std::size_t i = 0;
        auto need = [&](sync_state want) {
            while (i < states.size() && states[i] != want)
            {
                ++i;
            }
            if (i >= states.size())
            {
                return false;
            }
            ++i;
            return true;
        };
        return need(sync_state::synchronised) && need(sync_state::holdover) &&
               need(sync_state::unsynchronised) && need(sync_state::synchronised);
    }
};

discipline_config qual_config()
{
    discipline_config c{};
    c.time_constant_s = 8;
    c.acquisition_samples = 4;
    c.acquisition_min_span = 4s;
    c.reference_timeout = 8s;
    c.max_sample_age = 8s;
    c.stepout = 30s;
    c.target_max_error = 5ms;
    c.holdover_max_duration = 60s;
    c.holdover_max_error = 50ms;
    c.dispersion_rate = frequency_offset::from_ppb(50'000);
    c.frequency_uncertainty_floor = frequency_offset::from_ppb(100);
    c.aging_per_hour = frequency_offset::from_ppb(1'000);
    return c;
}

void feed(sim_bench<4>& b, int64_t seconds, double error_ns = 0.0)
{
    b.run_until(b.true_ns() + seconds * k_ns, k_ns, [&](sim_bench<4>& s) {
        s.deliver(s.observation(1, error_ns, 1us, trust_level::authenticated));
    });
}

TEST(holdover_qualification, sync_loss_growth_expiry_recovery_vs_uncertainty_contract)
{
    constexpr double k_osc_ppb = 25'000.0;
    sim_bench<4>::options o{};
    o.cfg = qual_config();
    o.oscillator_ppb = [](double) { return k_osc_ppb; };

    sim_bench<4> b(o);
    ASSERT_EQ(b.init_result(), errc::ok);

    transition_log log;
    uint64_t contract_violations = 0;
    uint64_t holdover_samples = 0;
    int64_t max_error_at_entry = 0;
    int64_t max_error_peak = 0;
    bool saw_growth = false;

    auto sample_contract = [&](sim_bench<4>& s) {
        const clock_quality q = s.tk.quality();
        log.note(q.state);
        const int64_t abs_err = std::llabs(s.realtime_error());
        if (q.state == sync_state::synchronised || q.state == sync_state::degraded ||
            q.state == sync_state::holdover)
        {
            if (q.max_error != nanoseconds::max() && abs_err > q.max_error.count())
            {
                ++contract_violations;
            }
            if (q.est_error > q.max_error)
            {
                ++contract_violations;
            }
            if (q.max_error < nanoseconds::zero() || q.est_error < nanoseconds::zero())
            {
                ++contract_violations;
            }
        }
        if (q.state == sync_state::holdover)
        {
            ++holdover_samples;
            if (max_error_at_entry == 0)
            {
                max_error_at_entry = q.max_error.count();
            }
            if (q.max_error.count() > max_error_peak)
            {
                max_error_peak = q.max_error.count();
            }
            if (max_error_at_entry > 0 && q.max_error.count() > max_error_at_entry)
            {
                saw_growth = true;
            }
        }
    };

    feed(b, 90);
    sample_contract(b);
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.engine().stats().holdover_entries, 0U);
    const uint32_t steps_before = b.engine().stats().steps;
    EXPECT_LT(std::llabs(b.realtime_error()), 100'000);

    b.run_until(b.true_ns() + 20 * k_ns, k_ns, [&](sim_bench<4>& s) { sample_contract(s); });
    ASSERT_EQ(b.tk.quality().state, sync_state::holdover);
    EXPECT_EQ(b.engine().stats().holdover_entries, 1U);
    EXPECT_GT(holdover_samples, 0U);

    const int64_t err_at_entry = std::llabs(b.realtime_error());
    b.run_until(b.true_ns() + 40 * k_ns, k_ns, [&](sim_bench<4>& s) { sample_contract(s); });
    EXPECT_TRUE(saw_growth) << "published max_error must increase during holdover";
    EXPECT_GT(max_error_peak, max_error_at_entry);
    EXPECT_EQ(b.tk.quality().state, sync_state::holdover);
    EXPECT_LE(std::llabs(b.realtime_error()), b.tk.quality().max_error.count());
    EXPECT_GE(std::llabs(b.realtime_error()) + 50'000, err_at_entry);

    b.run_until(b.true_ns() + 50 * k_ns, k_ns, [&](sim_bench<4>& s) { sample_contract(s); });
    ASSERT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_EQ(b.engine().stats().holdover_expiries, 1U);
    EXPECT_EQ(b.tk.quality().trust, trust_level::untrusted);

    feed(b, 60);
    sample_contract(b);
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);
    EXPECT_EQ(b.engine().stats().steps, steps_before);
    EXPECT_EQ(b.monotonic_violations, 0U);
    EXPECT_EQ(contract_violations, 0U);
    EXPECT_TRUE(log.saw_sequence()) << "missing required state subsequence";
}

TEST(holdover_qualification, expiry_by_max_error_bound)
{
    // holdover_max_error large enough to publish holdover for >=1 service, then expire by
    // error growth (not by duration). Sample every 100 ms so the holdover state is observed.
    discipline_config c = qual_config();
    c.holdover_max_duration = 24h;
    c.holdover_max_error = 5ms;
    c.dispersion_rate = frequency_offset::from_ppb(500'000); // 500 ppm
    c.service_interval = 100ms;

    sim_bench<4>::options o{};
    o.cfg = c;
    o.oscillator_ppb = [](double) { return 100'000.0; }; // 100 ppm residual

    sim_bench<4> b(o);
    ASSERT_EQ(b.init_result(), errc::ok);
    feed(b, 90);
    ASSERT_EQ(b.tk.quality().state, sync_state::synchronised);

    transition_log log;
    uint64_t contract_violations = 0;
    b.run_until(b.true_ns() + 30 * k_ns, 100'000'000, [&](sim_bench<4>& s) {
        const clock_quality q = s.tk.quality();
        log.note(q.state);
        if ((q.state == sync_state::holdover || q.state == sync_state::synchronised) &&
            q.max_error != nanoseconds::max() &&
            std::llabs(s.realtime_error()) > q.max_error.count())
        {
            ++contract_violations;
        }
    });

    EXPECT_GE(b.engine().stats().holdover_entries, 1U);
    EXPECT_EQ(b.tk.quality().state, sync_state::unsynchronised);
    EXPECT_GE(b.engine().stats().holdover_expiries, 1U);
    EXPECT_EQ(contract_violations, 0U);

    std::size_t i = 0;
    auto need = [&](sync_state want) {
        while (i < log.states.size() && log.states[i] != want)
        {
            ++i;
        }
        if (i >= log.states.size())
        {
            return false;
        }
        ++i;
        return true;
    };
    EXPECT_TRUE(need(sync_state::synchronised));
    EXPECT_TRUE(need(sync_state::holdover));
    EXPECT_TRUE(need(sync_state::unsynchronised));
}

} // namespace
} // namespace chronos::discipline
