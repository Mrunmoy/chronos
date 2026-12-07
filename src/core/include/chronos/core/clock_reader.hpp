// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file clock_reader.hpp
/// @brief Read-only view of the local clocks, injected into protocol and reference modules.
///
/// Protocol modules (NTP, PTP, GNSS) depend on this interface rather than on the timekeeper,
/// so they stay usable with any local timebase.

#pragma once

#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"

namespace chronos::core
{

class clock_reader
{
public:
    /// @brief Disciplined monotonic time; never decreases.
    [[nodiscard]] virtual monotonic_time monotonic_now() const noexcept = 0;

    /// @brief Current realtime (POSIX/UTC) estimate; may step. Check quality() before trusting.
    [[nodiscard]] virtual realtime_time realtime_now() const noexcept = 0;

    /// @brief Map a recent monotonic instant onto the current realtime timeline.
    ///
    /// Exact relative to the current realtime offset; a realtime step after @p t is applied.
    [[nodiscard]] virtual realtime_time to_realtime(monotonic_time t) const noexcept = 0;

    /// @brief Current synchronisation quality of realtime.
    [[nodiscard]] virtual clock_quality quality() const noexcept = 0;

protected:
    ~clock_reader() = default;
};

} // namespace chronos::core
