// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file selection.hpp
/// @brief Selection, cluster and combine algorithms (RFC 5905 §11.2) in integer nanoseconds.
///
/// * Selection (§11.2.1, with errata 4366 and 6207): Marzullo-style intersection of correctness
///   intervals [theta - lambda, theta + lambda]; the number of allowed falsetickers grows until
///   a non-empty interval holds the midpoints of a majority. Truechimers are the candidates whose
///   offset lies inside the interval (the §11.2.1 text; ntpd's interval-overlap variant is not
///   used). Edges with equal values are ordered low, mid, high.
/// * Cluster (§11.2.2): survivors ordered by stratum * MAXDIST + lambda; the candidate with the
///   largest selection jitter is discarded until that jitter is below the smallest peer jitter
///   or only NMIN remain.
/// * Combine (§11.2.3, A.5.5.5): offsets weighted by 1/lambda; the selection jitter PSI_s is the
///   weighted RMS of offsets relative to the system peer, and the system jitter is
///   PSI = sqrt(PSI_s^2 + PSI_p^2) with PSI_p the system peer's jitter.
/// * System peer: the first survivor, except that the previous system peer is kept when it
///   survived with the same stratum (A.5.5.1 clock-hop avoidance).
///
/// The clock discipline itself (§11.3) is not implemented here (workstream D owns it).

#pragma once

#include "chronos/core/time.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::ntp
{

inline constexpr size_t k_min_candidates = 1; ///< CMIN.
inline constexpr size_t k_min_survivors = 3;  ///< NMIN.

/// @brief One fit association offered to the system process.
struct candidate
{
    size_t association{0};      ///< Caller's association index.
    nanoseconds offset{0};      ///< theta.
    nanoseconds jitter{0};      ///< psi.
    nanoseconds root_distance{0}; ///< lambda.
    uint8_t stratum{0};
};

/// @brief One correctness-interval endpoint (caller-provided scratch, 3 per candidate).
struct interval_edge
{
    int64_t value{0};
    int8_t type{0}; ///< -1 low, 0 mid, +1 high.
};

struct selection_params
{
    size_t min_candidates{k_min_candidates};
    size_t min_survivors{k_min_survivors};
};

struct selection_result
{
    bool synchronised{false};    ///< A majority clique with at least min_candidates exists.
    size_t truechimers{0};
    size_t survivors{0};         ///< After clustering; their candidates are first in the span.
    size_t system_association{0};
    nanoseconds low{0};          ///< Intersection interval.
    nanoseconds high{0};
    nanoseconds offset{0};       ///< Combined THETA.
    nanoseconds selection_jitter{0}; ///< PSI_s.
    nanoseconds jitter{0};       ///< PSI.
};

/// @brief Run selection, cluster and combine.
/// @param candidates Fit associations; reordered in place (survivors first, system peer first
///        among them).
/// @param scratch At least 3 * candidates.size() entries.
/// @param previous_system Association index of the current system peer, or SIZE_MAX.
[[nodiscard]] selection_result select_combine(std::span<candidate> candidates,
                                              std::span<interval_edge> scratch,
                                              const selection_params& params,
                                              size_t previous_system) noexcept;

} // namespace chronos::ntp
