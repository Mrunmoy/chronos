// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/clock_filter.hpp"
#include "chronos/ntp/on_wire.hpp"
#include "chronos/ntp/selection.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

namespace chronos::ntp
{
namespace
{

struct filter_vector
{
    int64_t scenario;
    int64_t precision;
    int64_t offset;
    int64_t delay;
    int64_t dispersion;
    int64_t t;
    int64_t published;
    int64_t out_offset;
    int64_t out_delay;
    int64_t out_dispersion;
    int64_t out_jitter;
    int64_t out_t;
};

struct candidate_row
{
    int64_t association;
    int64_t offset;
    int64_t jitter;
    int64_t root_distance;
    int64_t stratum;
};

struct selection_vector
{
    int64_t count;
    candidate_row cands[8];
    bool synchronised;
    int64_t low;
    int64_t high;
    int64_t truechimers;
    int64_t survivors;
    int64_t survivor_ids[8];
    int64_t offset;
    int64_t selection_jitter;
    int64_t jitter;
};

#include "ntp_mitigation_vectors.inc"

monotonic_time at(int64_t ns)
{
    return monotonic_time{nanoseconds{ns}};
}

// ── clock filter ────────────────────────────────────────────────

TEST(ntp_clock_filter, matches_independent_reference)
{
    clock_filter f;
    int64_t scenario = -1;
    size_t checked = 0;
    for (const filter_vector& v : k_filter_vectors)
    {
        if (v.scenario != scenario)
        {
            f.reset();
            scenario = v.scenario;
        }
        const bool published = f.add(nanoseconds{v.offset}, nanoseconds{v.delay},
                                     nanoseconds{v.dispersion}, at(v.t),
                                     nanoseconds{v.precision}, seconds{64}, true);
        ASSERT_EQ(published, v.published != 0) << "scenario " << v.scenario << " t " << v.t;
        const filter_output& o = f.output();
        if (o.valid)
        {
            EXPECT_EQ(o.offset.count(), v.out_offset);
            EXPECT_EQ(o.delay.count(), v.out_delay);
            // Per-stage shifts floor separately: at most one nanosecond per stage.
            EXPECT_NEAR(static_cast<double>(o.dispersion.count()),
                        static_cast<double>(v.out_dispersion), 8.0);
            EXPECT_EQ(o.jitter.count(), v.out_jitter);
            EXPECT_EQ(o.t.time_since_epoch().count(), v.out_t);
            ++checked;
        }
    }
    EXPECT_GT(checked, 100U);
}

TEST(ntp_clock_filter, initial_dispersion_and_convergence)
{
    clock_filter f;
    EXPECT_FALSE(f.output().valid);
    EXPECT_EQ(f.dispersion_at(at(0)), k_max_dispersion);
    nanoseconds last = k_max_dispersion;
    for (int i = 0; i < 8; ++i)
    {
        ASSERT_TRUE(f.add(milliseconds{5}, milliseconds{10}, microseconds{10},
                          at(int64_t{64'000'000'000} * (i + 1)), nanoseconds{954}, seconds{64},
                          false));
        EXPECT_LT(f.output().dispersion, last);
        last = f.output().dispersion;
    }
    // §10 (c): after four valid samples the dispersion is below MAXDIST; after eight it is tiny.
    EXPECT_LT(last, milliseconds{10});
    EXPECT_EQ(f.output().jitter, nanoseconds{954}); // identical offsets: floored at precision
}

TEST(ntp_clock_filter, selects_lowest_delay_sample)
{
    clock_filter f;
    ASSERT_TRUE(f.add(milliseconds{9}, milliseconds{40}, microseconds{10}, at(1'000'000'000),
                      nanoseconds{1}, seconds{64}, false));
    ASSERT_TRUE(f.add(milliseconds{2}, milliseconds{4}, microseconds{10}, at(2'000'000'000),
                      nanoseconds{1}, seconds{64}, false));
    EXPECT_EQ(f.output().offset, milliseconds{2});
    // A later, slower sample does not displace it; with the system synchronised the old best is
    // not reused (prime directive).
    EXPECT_FALSE(f.add(milliseconds{30}, milliseconds{90}, microseconds{10}, at(3'000'000'000),
                       nanoseconds{1}, seconds{64}, true));
    EXPECT_EQ(f.output().offset, milliseconds{2});
}

TEST(ntp_clock_filter, step_is_held_off_for_two_poll_intervals)
{
    // RFC 5905 A.5.2 computes the jitter with the new best sample, so a lone low-delay spike
    // widens its own gate; the suppressor bites when the filter is self-consistent but far from
    // the last published offset, i.e. a level shift younger than 2 poll intervals.
    clock_filter f;
    const nanoseconds prec{100};
    ASSERT_TRUE(f.add(nanoseconds{0}, milliseconds{5}, microseconds{10}, at(1'000'000'000), prec,
                      seconds{64}, true));
    for (int i = 0; i < 8; ++i)
    {
        EXPECT_FALSE(f.add(milliseconds{10}, milliseconds{6}, microseconds{10},
                           at(int64_t{1'000'000'000} * (i + 2)), prec, seconds{64}, true))
            << i;
    }
    EXPECT_EQ(f.output().offset, nanoseconds{0});
    ASSERT_TRUE(f.add(milliseconds{10}, milliseconds{6}, microseconds{10},
                      at(int64_t{1'000'000'000} * 130), prec, seconds{64}, true));
    EXPECT_EQ(f.output().offset, milliseconds{10});
    EXPECT_EQ(f.output().jitter, prec);
}

TEST(ntp_clock_filter, dummy_tuples_age_out_real_samples)
{
    clock_filter f;
    ASSERT_TRUE(f.add(milliseconds{1}, milliseconds{5}, microseconds{10}, at(0), nanoseconds{1},
                      seconds{64}, false));
    for (int i = 0; i < 7; ++i)
    {
        f.add_dummy(at(int64_t{64'000'000'000} * (i + 1)));
    }
    EXPECT_TRUE(f.output().valid);
    f.add_dummy(at(int64_t{64'000'000'000} * 8));
    // Dispersion keeps growing at PHI while unused.
    EXPECT_GT(f.dispersion_at(at(int64_t{64'000'000'000} * 9)), f.output().dispersion);
    EXPECT_LE(f.dispersion_at(at(INT64_MAX / 2)), k_max_dispersion);
}

TEST(ntp_clock_filter, integer_sqrt)
{
    EXPECT_EQ(detail::isqrt(core::u128{0, 0}), 0U);
    EXPECT_EQ(detail::isqrt(core::u128{0, 15}), 3U);
    EXPECT_EQ(detail::isqrt(core::u128{0, 16}), 4U);
    EXPECT_EQ(detail::isqrt(core::mul_64x64(UINT64_MAX, UINT64_MAX)), UINT64_MAX);
    EXPECT_EQ(detail::isqrt(core::mul_64x64(3'000'000'000ULL, 3'000'000'001ULL)), 3'000'000'000U);
}

// ── selection / cluster / combine ───────────────────────────────

TEST(ntp_selection, matches_independent_reference)
{
    std::array<interval_edge, 24> edges{};
    size_t synced = 0;
    for (const selection_vector& v : k_selection_vectors)
    {
        std::array<candidate, 8> c{};
        const auto m = static_cast<size_t>(v.count);
        for (size_t i = 0; i < m; ++i)
        {
            c[i] = candidate{static_cast<size_t>(v.cands[i].association),
                             nanoseconds{v.cands[i].offset}, nanoseconds{v.cands[i].jitter},
                             nanoseconds{v.cands[i].root_distance},
                             static_cast<uint8_t>(v.cands[i].stratum)};
        }
        const selection_result r =
            select_combine(std::span<candidate>{c.data(), m}, edges, selection_params{}, SIZE_MAX);
        ASSERT_EQ(r.synchronised, v.synchronised);
        if (!r.synchronised)
        {
            continue;
        }
        ++synced;
        EXPECT_EQ(r.low.count(), v.low);
        EXPECT_EQ(r.high.count(), v.high);
        EXPECT_EQ(static_cast<int64_t>(r.truechimers), v.truechimers);
        ASSERT_EQ(static_cast<int64_t>(r.survivors), v.survivors);
        int64_t spread = 0;
        for (size_t i = 0; i < r.survivors; ++i)
        {
            EXPECT_EQ(static_cast<int64_t>(c[i].association), v.survivor_ids[i]);
            spread = std::max(spread, std::abs(c[i].offset.count() - c[0].offset.count()));
        }
        // Integer weights 2^40 / lambda carry a relative error below 1e-3 for lambda < 1 s.
        const double tol = 2.0 + static_cast<double>(spread) * 2e-3;
        EXPECT_NEAR(static_cast<double>(r.offset.count()), static_cast<double>(v.offset), tol);
        EXPECT_NEAR(static_cast<double>(r.selection_jitter.count()),
                    static_cast<double>(v.selection_jitter), tol);
        EXPECT_NEAR(static_cast<double>(r.jitter.count()), static_cast<double>(v.jitter), tol);
    }
    EXPECT_GT(synced, 150U);
}

candidate cand(size_t id, int64_t offset_ms, int64_t lambda_ms, uint8_t stratum = 2,
               int64_t jitter_us = 100)
{
    return candidate{id, milliseconds{offset_ms}, microseconds{jitter_us},
                     milliseconds{lambda_ms}, stratum};
}

TEST(ntp_selection, single_candidate_is_its_own_majority)
{
    std::array<candidate, 1> c{cand(4, 10, 50)};
    std::array<interval_edge, 3> e{};
    const selection_result r = select_combine(c, e, {}, SIZE_MAX);
    ASSERT_TRUE(r.synchronised);
    EXPECT_EQ(r.system_association, 4U);
    EXPECT_EQ(r.offset, milliseconds{10});
    EXPECT_EQ(r.selection_jitter, nanoseconds{0});
    EXPECT_EQ(r.jitter, microseconds{100});
}

TEST(ntp_selection, one_falseticker_among_four_is_discarded)
{
    std::array<candidate, 4> c{cand(0, 10, 30), cand(1, 12, 30), cand(2, 900, 30),
                               cand(3, 11, 30)};
    std::array<interval_edge, 12> e{};
    const selection_result r = select_combine(c, e, {}, SIZE_MAX);
    ASSERT_TRUE(r.synchronised);
    EXPECT_EQ(r.truechimers, 3U);
    for (size_t i = 0; i < r.survivors; ++i)
    {
        EXPECT_NE(c[i].association, 2U);
    }
    EXPECT_NEAR(static_cast<double>(r.offset.count()), 11e6, 1.1e6);
}

TEST(ntp_selection, no_majority_means_unsynchronised)
{
    std::array<candidate, 2> c{cand(0, 0, 10), cand(1, 500, 10)};
    std::array<interval_edge, 6> e{};
    EXPECT_FALSE(select_combine(c, e, {}, SIZE_MAX).synchronised);
    std::array<candidate, 3> d{cand(0, 0, 10), cand(1, 500, 10), cand(2, -700, 10)};
    std::array<interval_edge, 9> e3{};
    EXPECT_FALSE(select_combine(d, e3, {}, SIZE_MAX).synchronised);
}

TEST(ntp_selection, lower_stratum_and_distance_rank_first_and_clock_hop_is_avoided)
{
    std::array<candidate, 3> c{cand(0, 1, 40, 2), cand(1, 1, 20, 1), cand(2, 1, 10, 2)};
    std::array<interval_edge, 9> e{};
    selection_result r = select_combine(c, e, {}, SIZE_MAX);
    ASSERT_TRUE(r.synchronised);
    EXPECT_EQ(r.system_association, 1U); // stratum dominates the merit
    std::array<candidate, 3> d{cand(0, 1, 40, 2), cand(1, 1, 20, 2), cand(2, 1, 10, 2)};
    r = select_combine(d, e, {}, 0);
    EXPECT_EQ(r.system_association, 0U); // previous system peer kept at equal stratum
}

TEST(ntp_selection, cmin_and_scratch_bounds)
{
    std::array<candidate, 2> c{cand(0, 1, 40), cand(1, 2, 40)};
    std::array<interval_edge, 6> e{};
    selection_params p;
    p.min_candidates = 3;
    EXPECT_FALSE(select_combine(c, e, p, SIZE_MAX).synchronised);
    std::array<interval_edge, 5> small{};
    EXPECT_FALSE(select_combine(c, small, {}, SIZE_MAX).synchronised);
    EXPECT_FALSE(select_combine(std::span<candidate>{}, e, {}, SIZE_MAX).synchronised);
}

} // namespace
} // namespace chronos::ntp
