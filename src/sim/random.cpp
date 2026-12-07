// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/random.hpp"

#include "chronos/sim/engine.hpp"

#include <bit>
#include <cmath>
#include <cstdint>

namespace chronos::sim
{
namespace
{

constexpr uint64_t rotl(uint64_t x, int k) noexcept
{
    return (x << static_cast<unsigned>(k)) | (x >> static_cast<unsigned>(64 - k));
}

// fdlibm's split of ln 2: the high part has trailing zero bits so e * k_ln2_hi is exact for
// every binary exponent of a double.
constexpr double k_ln2_hi = 6.93147180369123816490e-01;
constexpr double k_ln2_lo = 1.90821492927058770002e-10;
constexpr double k_sqrt2 = 1.4142135623730951;

} // namespace

double det_log(double x) noexcept
{
    const uint64_t bits = std::bit_cast<uint64_t>(x);
    const uint64_t biased = (bits >> 52U) & 0x7FFU;
    if ((bits >> 63U) != 0U || biased == 0U || biased == 0x7FFU)
    {
        fatal("det_log: argument must be a positive finite normal number");
    }
    int64_t e = static_cast<int64_t>(biased) - 1023;
    double m = std::bit_cast<double>((bits & 0x000FFFFFFFFFFFFFULL) | (uint64_t{1023} << 52U));
    if (m > k_sqrt2)
    {
        m *= 0.5;
        ++e;
    }
    // log(1+f) = f - s*(f - R), s = f/(2+f), R = sum 2 s^(2k) / (2k+1).
    const double f = m - 1.0;
    const double s = f / (2.0 + f);
    const double z = s * s;
    double r = 2.0 / 25.0;
    r = 2.0 / 23.0 + z * r;
    r = 2.0 / 21.0 + z * r;
    r = 2.0 / 19.0 + z * r;
    r = 2.0 / 17.0 + z * r;
    r = 2.0 / 15.0 + z * r;
    r = 2.0 / 13.0 + z * r;
    r = 2.0 / 11.0 + z * r;
    r = 2.0 / 9.0 + z * r;
    r = 2.0 / 7.0 + z * r;
    r = 2.0 / 5.0 + z * r;
    r = 2.0 / 3.0 + z * r;
    r = z * r;
    const double log_m = f - s * (f - r);
    const auto de = static_cast<double>(e);
    return de * k_ln2_hi + (log_m + de * k_ln2_lo);
}

int64_t round_to_i64(double x) noexcept
{
    if (!(std::fabs(x) < 9.2e18))
    {
        fatal("round_to_i64: value out of int64 range");
    }
    const double a = std::fabs(x);
    double t = std::floor(a);
    if (a - t >= 0.5)
    {
        t += 1.0;
    }
    const auto r = static_cast<int64_t>(t);
    return x < 0.0 ? -r : r;
}

rng::rng(uint64_t seed) noexcept
    : m_seed(seed)
{
    uint64_t sm = seed;
    for (uint64_t& word : m_s)
    {
        word = splitmix64(sm);
    }
    if ((m_s[0] | m_s[1] | m_s[2] | m_s[3]) == 0U)
    {
        m_s[0] = 1U;
    }
}

uint64_t rng::next() noexcept
{
    const uint64_t result = rotl(m_s[1] * 5U, 7) * 9U;
    const uint64_t t = m_s[1] << 17U;
    m_s[2] ^= m_s[0];
    m_s[3] ^= m_s[1];
    m_s[1] ^= m_s[2];
    m_s[0] ^= m_s[3];
    m_s[2] ^= t;
    m_s[3] = rotl(m_s[3], 45);
    return result;
}

double rng::uniform01() noexcept
{
    return static_cast<double>(next() >> 11U) * 0x1.0p-53;
}

double rng::uniform(double lo, double hi) noexcept
{
    return lo + (hi - lo) * uniform01();
}

uint64_t rng::below(uint64_t n) noexcept
{
    if (n == 0U)
    {
        fatal("rng::below: n must be positive");
    }
    uint128 m = static_cast<uint128>(next()) * n;
    auto low = static_cast<uint64_t>(m);
    if (low < n)
    {
        const uint64_t threshold = (0U - n) % n;
        while (low < threshold)
        {
            m = static_cast<uint128>(next()) * n;
            low = static_cast<uint64_t>(m);
        }
    }
    return static_cast<uint64_t>(m >> 64U);
}

double rng::normal(double mean, double sd) noexcept
{
    if (m_has_cached)
    {
        m_has_cached = false;
        return mean + sd * m_cached_normal;
    }
    // Each attempt is accepted with probability pi/4; 1000 rejections in a row do not happen.
    for (int attempt = 0; attempt < 1000; ++attempt)
    {
        const double u = 2.0 * uniform01() - 1.0;
        const double v = 2.0 * uniform01() - 1.0;
        const double s = u * u + v * v;
        if (s >= 1.0 || s == 0.0)
        {
            continue;
        }
        const double f = std::sqrt(-2.0 * det_log(s) / s);
        m_cached_normal = v * f;
        m_has_cached = true;
        return mean + sd * (u * f);
    }
    fatal("rng::normal: rejection loop did not terminate");
}

double rng::exponential(double mean) noexcept
{
    return -mean * det_log(1.0 - uniform01());
}

bool rng::bernoulli(double p) noexcept
{
    return uniform01() < p;
}

} // namespace chronos::sim
