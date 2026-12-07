// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file correlator.hpp
/// @brief Mapping of hardware-clock packet timestamps onto the local monotonic timeline.
///
/// A sync::transport_timestamp of kind hardware is nanoseconds of a hardware clock (for example
/// a NIC's PTP hardware clock, PHC). Before the PTP port can use it, an injected
/// @ref timestamp_correlator maps it to local monotonic time and states the uncertainty of the
/// mapping. @ref linear_correlator builds that mapping from cross-timestamps: pairs of a
/// hardware-clock reading and the local monotonic readings bracketing it, as Linux provides
/// through PTP_SYS_OFFSET_PRECISE (a single simultaneous pair: before == after) or
/// PTP_SYS_OFFSET_EXTENDED (system time before and after each PHC read)
/// (Documentation/driver-api/ptp.rst, include/uapi/linux/ptp_clock.h). Obtaining those samples
/// is the platform adapter's job.
///
/// Validation scope: the mapping arithmetic is tested here with synthetic samples. Real
/// hardware timestamping (NIC/PHY latching, PHC cross-timestamps) is not available in the
/// development environment and is not validated.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::ptp
{

class timestamp_correlator
{
public:
    /// @brief Map @p hw_time of hardware clock @p hw_clock to local monotonic time.
    /// @return The local instant with its uncertainty (excluding the packet timestamp's own
    ///         uncertainty), errc::unavailable for an unknown clock or no correlation yet,
    ///         errc::stale when @p hw_time is further from the correlation point than allowed.
    [[nodiscard]] virtual result<chronos::timestamp<monotonic_domain>>
    to_monotonic(uint8_t hw_clock, nanoseconds hw_time) const noexcept = 0;

protected:
    ~timestamp_correlator() = default;
};

/// @brief One cross-timestamp sample.
struct cross_timestamp
{
    nanoseconds hw{0};             ///< Hardware clock reading.
    monotonic_time before{};       ///< Local monotonic time read just before the hw read.
    monotonic_time after{};        ///< ... and just after (== before for a precise sample).
};

/// @brief Piecewise-linear correlator over the last two cross-timestamps of one hardware clock.
///
/// mono(h) = mid_last + (h - hw_last) * (1 + rate), where mid is the midpoint of the
/// before/after bracket and rate is estimated from the last two samples. Uncertainty =
/// half bracket width + configured sample uncertainty + |h - hw_last| * (rate tolerance +
/// rate estimation error), the latter bounded by the two brackets over the sample spacing.
/// With a single sample the rate is taken as zero and only the tolerance applies.
///
/// @note Not thread-safe: add_sample() and to_monotonic() must not run concurrently.
class linear_correlator final : public timestamp_correlator
{
public:
    struct config
    {
        uint8_t hw_clock{0};
        nanoseconds max_extrapolation{1'000'000'000}; ///< Beyond this: errc::stale.
        uint32_t rate_tolerance_ppb{100'000};          ///< Unmodelled rate change bound.
        nanoseconds sample_uncertainty{0};             ///< Extra error per cross-timestamp.
    };

    explicit linear_correlator(const config& cfg) noexcept
        : m_cfg(cfg)
    {
    }

    /// @return errc::ok; errc::invalid_argument (sample ignored) when after < before or the
    ///         implied rate is not representable; errc::stale when the sample does not advance
    ///         both clocks past the previous one (for example after a hardware clock step): the
    ///         history is then restarted from this sample alone.
    [[nodiscard]] errc add_sample(const cross_timestamp& s) noexcept;
    void reset() noexcept
    {
        m_count = 0;
    }

    [[nodiscard]] result<chronos::timestamp<monotonic_domain>>
    to_monotonic(uint8_t hw_clock, nanoseconds hw_time) const noexcept override;

    /// @brief Estimated hardware-to-monotonic rate offset (ppb << 16); zero with one sample.
    [[nodiscard]] frequency_offset rate() const noexcept
    {
        return m_rate;
    }

private:
    config m_cfg;
    cross_timestamp m_prev{};
    cross_timestamp m_last{};
    uint8_t m_count{0};
    frequency_offset m_rate{};
    uint64_t m_rate_error_ppb{0};
};

} // namespace chronos::ptp
