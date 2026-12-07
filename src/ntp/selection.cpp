// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/ntp/selection.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/ntp/clock_filter.hpp"
#include "chronos/ntp/on_wire.hpp"

#include <utility>

namespace chronos::ntp
{
namespace
{

constexpr int64_t k_min_weighted_distance_ns = 1'000'000; // weights stay below 2^20
constexpr int64_t k_max_deviation_ns = int64_t{1} << 33;   // ~8.6 s, beyond any fit survivor

int64_t clamp_dev(int64_t d) noexcept
{
    if (d > k_max_deviation_ns)
    {
        return k_max_deviation_ns;
    }
    if (d < -k_max_deviation_ns)
    {
        return -k_max_deviation_ns;
    }
    return d;
}

uint64_t abs_u(int64_t v) noexcept
{
    return (v < 0) ? (~static_cast<uint64_t>(v) + 1U) : static_cast<uint64_t>(v);
}

bool edge_less(const interval_edge& a, const interval_edge& b) noexcept
{
    return (a.value < b.value) || (a.value == b.value && a.type < b.type);
}

int64_t merit(const candidate& c) noexcept
{
    return core::saturating_add(nanoseconds{k_max_distance.count() * c.stratum}, c.root_distance)
        .count();
}

} // namespace

selection_result select_combine(std::span<candidate> cands, std::span<interval_edge> scratch,
                                const selection_params& params, size_t previous_system) noexcept
{
    selection_result res;
    const size_t m = cands.size();
    if (m == 0U || m < params.min_candidates || scratch.size() < 3U * m)
    {
        return res;
    }

    // ── selection (intersection) ────────────────────────────────
    size_t n_edges = 0;
    for (const candidate& c : cands)
    {
        const int64_t lam = c.root_distance.count();
        scratch[n_edges++] = interval_edge{core::saturating_add(c.offset, nanoseconds{-lam}).count(),
                                           -1};
        scratch[n_edges++] = interval_edge{c.offset.count(), 0};
        scratch[n_edges++] = interval_edge{core::saturating_add(c.offset, nanoseconds{lam}).count(),
                                           1};
    }
    for (size_t i = 1; i < n_edges; ++i)
    {
        const interval_edge key = scratch[i];
        size_t j = i;
        while (j > 0U && edge_less(key, scratch[j - 1U]))
        {
            scratch[j] = scratch[j - 1U];
            --j;
        }
        scratch[j] = key;
    }

    const auto mi = static_cast<int64_t>(m);
    int64_t low = 0;
    int64_t high = 0;
    bool found_interval = false;
    for (int64_t allow = 0; 2 * allow < mi; ++allow)
    {
        int64_t found = 0;
        int64_t chime = 0;
        bool have_low = false;
        for (size_t i = 0; i < n_edges; ++i)
        {
            chime -= scratch[i].type;
            if (chime >= mi - allow)
            {
                low = scratch[i].value;
                have_low = true;
                break;
            }
            if (scratch[i].type == 0)
            {
                ++found;
            }
        }
        chime = 0;
        bool have_high = false;
        for (size_t i = n_edges; i > 0U; --i)
        {
            chime += scratch[i - 1U].type;
            if (chime >= mi - allow)
            {
                high = scratch[i - 1U].value;
                have_high = true;
                break;
            }
            if (scratch[i - 1U].type == 0)
            {
                ++found;
            }
        }
        if (found > allow)
        {
            continue;
        }
        if (have_low && have_high && high > low)
        {
            found_interval = true;
            break;
        }
    }
    if (!found_interval)
    {
        return res;
    }
    res.low = nanoseconds{low};
    res.high = nanoseconds{high};

    // Truechimers first, keeping their relative order (stable partition).
    size_t n = 0;
    for (size_t i = 0; i < m; ++i)
    {
        if (cands[i].offset.count() >= low && cands[i].offset.count() <= high)
        {
            const candidate keep = cands[i];
            for (size_t k = i; k > n; --k)
            {
                cands[k] = cands[k - 1U];
            }
            cands[n] = keep;
            ++n;
        }
    }
    res.truechimers = n;
    if (n < params.min_candidates || n == 0U)
    {
        return res;
    }

    // ── cluster ─────────────────────────────────────────────────
    for (size_t i = 1; i < n; ++i)
    {
        const candidate key = cands[i];
        size_t j = i;
        while (j > 0U && merit(key) < merit(cands[j - 1U]))
        {
            cands[j] = cands[j - 1U];
            --j;
        }
        cands[j] = key;
    }
    while (n > 1U)
    {
        int64_t psi_max = -1;
        size_t max_index = 0;
        int64_t psi_min = INT64_MAX;
        for (size_t i = 0; i < n; ++i)
        {
            if (cands[i].jitter.count() < psi_min)
            {
                psi_min = cands[i].jitter.count();
            }
            detail::square_sum sq;
            for (size_t j = 0; j < n; ++j)
            {
                if (j != i)
                {
                    sq.add(clamp_dev(cands[i].offset.count() - cands[j].offset.count()));
                }
            }
            const int64_t psi = sq.rms(n - 1U).count();
            if (psi > psi_max)
            {
                psi_max = psi;
                max_index = i;
            }
        }
        if (psi_max < psi_min || n <= params.min_survivors)
        {
            break;
        }
        for (size_t k = max_index; k + 1U < n; ++k)
        {
            cands[k] = cands[k + 1U];
        }
        --n;
    }
    res.survivors = n;

    // ── system peer (avoid clock hopping) ───────────────────────
    for (size_t i = 1; i < n; ++i)
    {
        if (cands[i].association == previous_system && cands[i].stratum == cands[0].stratum)
        {
            std::swap(cands[0], cands[i]);
            break;
        }
    }
    res.system_association = cands[0].association;

    // ── combine ─────────────────────────────────────────────────
    const int64_t ref = cands[0].offset.count();
    int64_t wsum = 0;
    int64_t wdev = 0;
    core::u128 wsq{};
    for (size_t i = 0; i < n; ++i)
    {
        int64_t lam = cands[i].root_distance.count();
        if (lam < k_min_weighted_distance_ns)
        {
            lam = k_min_weighted_distance_ns;
        }
        const int64_t w = (int64_t{1} << 40) / lam;
        const int64_t d = clamp_dev(cands[i].offset.count() - ref);
        wsum += w;
        wdev += w * d;
        wsq = core::add(wsq, core::mul_64x64(abs_u(d) * static_cast<uint64_t>(w), abs_u(d)));
    }
    res.offset = nanoseconds{ref + core::div_round(wdev, wsum, rounding::nearest)};
    detail::square_sum ss;
    ss.sum = wsq;
    res.selection_jitter = ss.rms(static_cast<uint64_t>(wsum));
    detail::square_sum total;
    total.add(res.selection_jitter.count());
    total.add(cands[0].jitter.count());
    res.jitter = total.rms(1U);
    res.synchronised = true;
    return res;
}

} // namespace chronos::ntp
