// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file stress_support.hpp
/// @brief Shared helpers for the accelerated stress tests (ctest label "stress").

#pragma once

#include <cstdint>
#include <cstdlib>

namespace chronos::stress
{

/// @brief Duration multiplier from CHRONOS_STRESS_SCALE (default 1, clamped to 1..1000).
///        Scale only lengthens a run; seeds and checked invariants stay the same.
[[nodiscard]] inline int64_t scale() noexcept
{
    const char* s = std::getenv("CHRONOS_STRESS_SCALE");
    if (s == nullptr)
    {
        return 1;
    }
    const long v = std::strtol(s, nullptr, 10);
    return v < 1 ? 1 : (v > 1000 ? 1000 : v);
}

/// @brief Seed from CHRONOS_STRESS_SEED, or @p fallback. Every test records the seed it used.
[[nodiscard]] inline uint64_t seed(uint64_t fallback) noexcept
{
    const char* s = std::getenv("CHRONOS_STRESS_SEED");
    return s == nullptr ? fallback : std::strtoull(s, nullptr, 0);
}

/// @brief FNV-1a accumulator for run fingerprints (bit-identical reruns).
struct fingerprint
{
    uint64_t value{0xcbf29ce484222325ULL};

    void add(uint64_t v) noexcept
    {
        for (unsigned i = 0; i < 8U; ++i)
        {
            value ^= (v >> (8U * i)) & 0xFFU;
            value *= 0x100000001b3ULL;
        }
    }
    void add(int64_t v) noexcept
    {
        add(static_cast<uint64_t>(v));
    }
};

} // namespace chronos::stress
