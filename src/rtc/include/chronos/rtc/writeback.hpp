// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file writeback.hpp
/// @brief When and what to write back into the RTC, and RTC frequency calibration.
///
/// The RTC is only ever written from a realtime that is synchronised to a sufficiently
/// trusted reference within an error bound, so an unsynchronised estimate (which may itself
/// have come from the RTC) is never written back and laundered into "set" status.

#pragma once

#include "chronos/calendar/instant.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"
#include "chronos/rtc/persistent_state.hpp"
#include "chronos/rtc/rtc_device.hpp"

#include <chrono>
#include <cstdint>

namespace chronos::rtc
{

struct writeback_config
{
    nanoseconds min_interval{std::chrono::hours{1}};  ///< Never write more often (bus/wear).
    nanoseconds max_interval{std::chrono::hours{24}}; ///< Refresh at least this often.
    /// Write early when the RTC's predicted error (drift bound x time since the last write)
    /// reaches this.
    nanoseconds max_rtc_error{std::chrono::milliseconds{500}};
    nanoseconds max_realtime_error{std::chrono::milliseconds{100}}; ///< Required realtime bound.
    trust_level min_trust{trust_level::unauthenticated};
    bool allow_holdover{false}; ///< Also write while in holdover within max_realtime_error.
};

enum class writeback_decision : uint8_t
{
    write,
    not_synchronised, ///< Realtime is not synchronised (or holdover not allowed).
    untrusted,        ///< Reference trust below writeback_config::min_trust.
    inaccurate,       ///< Realtime max_error above writeback_config::max_realtime_error.
    too_soon,         ///< Within min_interval of the last write.
    not_due,          ///< Eligible, but the RTC is not predicted to need it yet.
};

/// @brief Write-back scheduling state. Not thread-safe; owned by one service context.
class writeback_policy
{
public:
    writeback_policy(const writeback_config& config, const rtc_info& info) noexcept;

    /// @brief Decide whether to write now. The first eligible evaluation after construction
    ///        always says write.
    [[nodiscard]] writeback_decision evaluate(monotonic_time now,
                                              const clock_quality& realtime_quality) const noexcept;

    /// @brief Record a completed write at monotonic @p now with set uncertainty @p uncertainty.
    void on_written(monotonic_time now, nanoseconds uncertainty) noexcept;

    /// @brief Predicted RTC error bound at @p now (nanoseconds::max() before the first write).
    [[nodiscard]] nanoseconds predicted_rtc_error(monotonic_time now) const noexcept;

private:
    writeback_config m_config;
    uint32_t m_drift_bound_ppb;
    bool m_written{false};
    monotonic_time m_last_write{};
    nanoseconds m_last_uncertainty{0};
};

/// @brief What to write and when.
struct write_plan
{
    rtc_time value{};           ///< Device value to write.
    realtime_time at{};         ///< Realtime instant at which to perform the write.
    nanoseconds uncertainty{0}; ///< RTC set error, excluding the caller's scheduling latency.
};

/// @brief Plan a write from realtime @p now (error bound @p realtime_error). For devices with
///        a resolution of 1 s or coarser the write is aligned to the next resolution
///        boundary (most such devices restart their divider on write); finer devices are
///        written with @p now directly.
/// @return errc::out_of_range when the time does not fit the device's year range.
[[nodiscard]] result<write_plan> plan_write(realtime_time now, nanoseconds realtime_error,
                                            rtc_format format, const rtc_info& info) noexcept;

/// @brief Record in @p state that the RTC was set to @p written with @p uncertainty.
void record_rtc_set(persistent_state& state, const calendar::posix_instant& written,
                    nanoseconds uncertainty) noexcept;

/// @brief One simultaneous comparison of the RTC with a synchronised realtime.
struct rtc_comparison
{
    calendar::posix_instant rtc{}; ///< RTC reading (start of its resolution interval).
    realtime_time reference{};     ///< Realtime at the same instant.
    nanoseconds reference_error{0};
};

struct rtc_frequency_estimate
{
    frequency_offset frequency{};   ///< Positive: RTC runs fast.
    frequency_offset uncertainty{}; ///< Half-width bound.
};

/// @brief RTC frequency error from two comparisons (the RTC must not be set in between):
///        f = (d_rtc - d_ref) / d_ref, bound (resolution + both reference errors) / d_ref.
/// @return errc::invalid_argument unless the reference interval is positive,
///         errc::out_of_range beyond +/-1000 ppm (not a working crystal).
[[nodiscard]] result<rtc_frequency_estimate>
estimate_rtc_frequency(const rtc_comparison& first, const rtc_comparison& second,
                       nanoseconds rtc_resolution) noexcept;

} // namespace chronos::rtc
