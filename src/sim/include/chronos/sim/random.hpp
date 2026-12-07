// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file random.hpp
/// @brief Seeded pseudo-random numbers whose output is bit-identical on every conforming
///        IEEE-754 platform (GCC, Clang, x86-64, AArch64).
///
/// Algorithms (all implemented here; no std:: distribution is used because their output is
/// implementation-defined and differs between standard libraries):
/// * Generator: xoshiro256** 1.0 (Blackman and Vigna, 2018), state seeded with four successive
///   outputs of splitmix64 started at the seed.
/// * splitmix64(x): x += 0x9E3779B97F4A7C15; z = x; z = (z ^ z>>30) * 0xBF58476D1CE4E5B9;
///   z = (z ^ z>>27) * 0x94D049BB133111EB; return z ^ z>>31.
/// * Stream derivation: derive_seed(seed, stream) = splitmix64(seed ^ splitmix64(stream)),
///   each splitmix64 evaluated once from the given state.
/// * uniform01: (next() >> 11) * 2^-53, in [0, 1).
/// * below(n): Lemire's nearly-divisionless method, unbiased, in [0, n).
/// * normal: Marsaglia polar method; the second variate of each pair is cached.
/// * exponential: -mean * log(1 - uniform01()).
/// * log: @ref det_log, a fixed sequence of IEEE-754 basic operations (no libm).
///
/// Floating-point code is compiled with -ffp-contract=off so no fused multiply-add changes the
/// rounding on any architecture.

#pragma once

#include <cstdint>

namespace chronos::sim
{

/// Native 128-bit integers (GCC and Clang on every 64-bit host the simulator targets).
__extension__ typedef unsigned __int128 uint128;
__extension__ typedef __int128 int128;

/// @brief One splitmix64 step from @p state (see file comment); also a 64-bit mixer.
[[nodiscard]] constexpr uint64_t splitmix64(uint64_t& state) noexcept
{
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

/// @brief Seed of independent stream @p stream derived from @p seed.
[[nodiscard]] constexpr uint64_t derive_seed(uint64_t seed, uint64_t stream) noexcept
{
    uint64_t s = stream;
    uint64_t t = seed ^ splitmix64(s);
    return splitmix64(t);
}

/// @brief Natural logarithm of a positive finite normal double, computed with a fixed sequence
///        of basic IEEE-754 operations (error below 2 ulp). Fatal for other inputs.
[[nodiscard]] double det_log(double x) noexcept;

/// @brief Round to nearest integer, halves away from zero, as int64. Fatal if out of range.
[[nodiscard]] int64_t round_to_i64(double x) noexcept;

class rng
{
public:
    explicit rng(uint64_t seed) noexcept;
    rng(uint64_t seed, uint64_t stream) noexcept
        : rng(derive_seed(seed, stream))
    {
    }

    /// @brief Next raw 64-bit output of xoshiro256**.
    [[nodiscard]] uint64_t next() noexcept;

    /// @brief Uniform double in [0, 1) with 53 random bits.
    [[nodiscard]] double uniform01() noexcept;

    /// @brief Uniform double in [lo, hi).
    [[nodiscard]] double uniform(double lo, double hi) noexcept;

    /// @brief Unbiased uniform integer in [0, n); n must be > 0.
    [[nodiscard]] uint64_t below(uint64_t n) noexcept;

    /// @brief Normal variate with mean @p mean and standard deviation @p sd.
    [[nodiscard]] double normal(double mean = 0.0, double sd = 1.0) noexcept;

    /// @brief Exponential variate with mean @p mean.
    [[nodiscard]] double exponential(double mean) noexcept;

    /// @brief True with probability @p p. Always consumes exactly one output, so the stream
    ///        position does not depend on @p p.
    [[nodiscard]] bool bernoulli(double p) noexcept;

    /// @brief Seed used to construct this generator.
    [[nodiscard]] uint64_t seed() const noexcept
    {
        return m_seed;
    }

private:
    uint64_t m_seed;
    uint64_t m_s[4]{};
    double m_cached_normal{0.0};
    bool m_has_cached{false};
};

} // namespace chronos::sim
