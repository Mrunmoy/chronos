// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/rtc/boot.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/u128.hpp"

namespace chronos::rtc
{
namespace
{

constexpr uint64_t k_scaled_ppb_per_unit =
    static_cast<uint64_t>(frequency_offset::k_scale) * 1'000'000'000U;

[[nodiscard]] uint64_t magnitude(int64_t v) noexcept
{
    return v < 0 ? uint64_t{0} - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
}

/// |duration| x scaled_ppb / (k_scale * 1e9 + bias), saturating at int64 max.
[[nodiscard]] int64_t scaled_product(uint64_t duration_ns, uint64_t scaled_ppb,
                                     uint64_t divisor) noexcept
{
    uint64_t rem = 0;
    bool overflowed = false;
    const uint64_t q = core::mul_div(duration_ns, scaled_ppb, divisor, rem, overflowed);
    if (overflowed || q > static_cast<uint64_t>(nanoseconds::max().count()))
    {
        return nanoseconds::max().count();
    }
    return static_cast<int64_t>(q);
}

[[nodiscard]] clock_quality unsynchronised_quality(nanoseconds uncertainty) noexcept
{
    clock_quality q{};
    q.state = sync_state::unsynchronised;
    q.trust = trust_level::untrusted;
    q.leap = leap_indicator::unknown;
    q.max_error = uncertainty;
    q.est_error = uncertainty;
    q.tai_offset_valid = false;
    return q;
}

[[nodiscard]] errc from_rtc(const calendar::posix_instant& reading, const rtc_info& info,
                            monotonic_time before, monotonic_time after,
                            const persistent_state* state, const boot_config& config,
                            boot_estimate& out) noexcept
{
    if (info.resolution.count() <= 0 || after < before)
    {
        return errc::invalid_argument;
    }
    if (reading < config.earliest_plausible || reading > config.latest_plausible)
    {
        return errc::rejected;
    }
    const result<realtime_time> rt = calendar::to_realtime(reading);
    if (!rt)
    {
        return errc::out_of_range;
    }
    if (state != nullptr && state->last_known_good_valid)
    {
        const result<realtime_time> lkg = calendar::to_realtime(state->last_known_good);
        if (lkg)
        {
            const nanoseconds slack =
                core::saturating_add(state->last_known_good_uncertainty, config.backward_tolerance);
            if (rt.value().time_since_epoch() <
                core::saturating_add(lkg.value().time_since_epoch(), -slack))
            {
                return errc::rejected;
            }
        }
    }

    const nanoseconds window = after - before;
    const nanoseconds half_res = info.resolution / 2;
    nanoseconds estimate = core::saturating_add(rt.value().time_since_epoch(), half_res);
    nanoseconds uncertainty = nanoseconds::max();

    if (state != nullptr && state->rtc_set_valid)
    {
        const result<realtime_time> set = calendar::to_realtime(state->rtc_last_set);
        if (!set)
        {
            return errc::out_of_range;
        }
        nanoseconds age = rt.value() - set.value();
        if (age.count() < 0)
        {
            if (-age > core::saturating_add(state->rtc_set_uncertainty, config.backward_tolerance))
            {
                return errc::rejected; // RTC reads earlier than when it was set
            }
            age = nanoseconds{0};
        }
        const uint64_t age_ns = magnitude(age.count());
        uint64_t drift_scaled = static_cast<uint64_t>(info.drift_bound_ppb) *
                                static_cast<uint64_t>(frequency_offset::k_scale);
        if (state->rtc_calibration_valid)
        {
            // True elapsed = RTC elapsed / (1 + f): subtract RTC elapsed * f / (1 + f).
            const int64_t f = state->rtc_frequency.scaled_ppb;
            const uint64_t divisor =
                static_cast<uint64_t>(static_cast<int64_t>(k_scaled_ppb_per_unit) + f);
            const int64_t correction = scaled_product(age_ns, magnitude(f), divisor);
            estimate =
                core::saturating_add(estimate, nanoseconds{f < 0 ? correction : -correction});
            drift_scaled = magnitude(state->rtc_frequency_uncertainty.scaled_ppb);
        }
        const nanoseconds drift{scaled_product(age_ns, drift_scaled, k_scaled_ppb_per_unit)};
        uncertainty = core::saturating_add(core::saturating_add(half_res, window / 2),
                                           core::saturating_add(state->rtc_set_uncertainty, drift));
    }

    out.source = boot_source::rtc;
    out.time = realtime_time{estimate};
    out.at = before + window / 2;
    out.uncertainty = uncertainty;
    out.quality = unsynchronised_quality(uncertainty);
    out.rtc_error = errc::ok;
    return errc::ok;
}

} // namespace

result<boot_estimate> estimate_boot_time(rtc_device& device, const core::clock_reader& clocks,
                                         const persistent_state* state,
                                         const boot_config& config) noexcept
{
    const rtc_info info = device.info();
    rtc_time raw{};
    rtc_status status{};
    const monotonic_time before = clocks.monotonic_now();
    errc rtc_error = device.read(raw, status);
    const monotonic_time after = clocks.monotonic_now();

    boot_estimate out{};
    if (rtc_error == errc::ok && (!status.time_valid || status.oscillator_stopped))
    {
        rtc_error = errc::invalid_state;
    }
    if (rtc_error == errc::ok)
    {
        const result<calendar::posix_instant> reading = to_posix(raw);
        rtc_error = reading ? from_rtc(reading.value(), info, before, after, state, config, out)
                            : errc::rejected;
    }
    if (rtc_error == errc::ok)
    {
        return out;
    }

    if (config.use_last_known_good_fallback && state != nullptr && state->last_known_good_valid)
    {
        const result<realtime_time> lkg = calendar::to_realtime(state->last_known_good);
        if (lkg)
        {
            out.source = boot_source::last_known_good;
            out.time = lkg.value();
            out.at = after;
            out.uncertainty = nanoseconds::max(); // power-off duration unknown
            out.quality = unsynchronised_quality(out.uncertainty);
            out.rtc_error = rtc_error;
            return out;
        }
    }
    return rtc_error;
}

} // namespace chronos::rtc
