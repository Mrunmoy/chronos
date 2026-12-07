// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/rtc/writeback.hpp"

#include "chronos/core/arithmetic.hpp"
#include "chronos/core/u128.hpp"

namespace chronos::rtc
{
namespace
{

constexpr uint64_t k_scaled_ppb_per_unit =
    static_cast<uint64_t>(frequency_offset::k_scale) * 1'000'000'000U;
constexpr int64_t k_max_scaled_ppb = int64_t{1'000'000} * frequency_offset::k_scale;

[[nodiscard]] uint64_t magnitude(int64_t v) noexcept
{
    return v < 0 ? uint64_t{0} - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
}

/// a * b / d for non-negative a, positive d; errc::overflow beyond int64.
[[nodiscard]] result<int64_t> mul_div_checked(uint64_t a, uint64_t b, uint64_t d) noexcept
{
    uint64_t rem = 0;
    bool overflowed = false;
    const uint64_t q = core::mul_div(a, b, d, rem, overflowed);
    if (overflowed || q > static_cast<uint64_t>(INT64_MAX))
    {
        return errc::overflow;
    }
    return static_cast<int64_t>(q);
}

} // namespace

// ── writeback_policy ────────────────────────────────────────────

writeback_policy::writeback_policy(const writeback_config& config, const rtc_info& info) noexcept
    : m_config(config)
    , m_drift_bound_ppb(info.drift_bound_ppb)
{
}

nanoseconds writeback_policy::predicted_rtc_error(monotonic_time now) const noexcept
{
    if (!m_written || now < m_last_write)
    {
        return nanoseconds::max();
    }
    const auto since = static_cast<uint64_t>((now - m_last_write).count());
    const result<int64_t> drift = mul_div_checked(since, m_drift_bound_ppb, 1'000'000'000U);
    if (!drift)
    {
        return nanoseconds::max();
    }
    return core::saturating_add(m_last_uncertainty, nanoseconds{drift.value()});
}

writeback_decision writeback_policy::evaluate(monotonic_time now,
                                              const clock_quality& q) const noexcept
{
    const bool synchronised = q.state == sync_state::synchronised ||
                              (m_config.allow_holdover && q.state == sync_state::holdover);
    if (!synchronised)
    {
        return writeback_decision::not_synchronised;
    }
    if (q.trust < m_config.min_trust)
    {
        return writeback_decision::untrusted;
    }
    if (q.max_error > m_config.max_realtime_error || q.max_error.count() < 0)
    {
        return writeback_decision::inaccurate;
    }
    if (!m_written)
    {
        return writeback_decision::write;
    }
    if (now < m_last_write || now - m_last_write < m_config.min_interval)
    {
        return writeback_decision::too_soon;
    }
    if (now - m_last_write >= m_config.max_interval ||
        predicted_rtc_error(now) >= m_config.max_rtc_error)
    {
        return writeback_decision::write;
    }
    return writeback_decision::not_due;
}

void writeback_policy::on_written(monotonic_time now, nanoseconds uncertainty) noexcept
{
    m_written = true;
    m_last_write = now;
    m_last_uncertainty = uncertainty;
}

// ── planning and calibration ────────────────────────────────────

result<write_plan> plan_write(realtime_time now, nanoseconds realtime_error, rtc_format format,
                              const rtc_info& info) noexcept
{
    if (info.resolution.count() <= 0 || realtime_error.count() < 0)
    {
        return errc::invalid_argument;
    }
    realtime_time at = now;
    if (info.resolution >= std::chrono::seconds{1})
    {
        const int64_t res = info.resolution.count();
        const int64_t t = now.time_since_epoch().count();
        int64_t q = t / res;
        if (q * res < t)
        {
            ++q;
        }
        int64_t boundary = 0;
        if (core::mul_overflows(q, res, boundary))
        {
            return errc::overflow;
        }
        at = realtime_time{nanoseconds{boundary}};
    }
    const calendar::posix_instant p = calendar::from_realtime(at);
    const result<rtc_time> value = from_posix(p, format, info);
    if (!value)
    {
        return value.error();
    }
    return write_plan{value.value(), at, realtime_error};
}

void record_rtc_set(persistent_state& state, const calendar::posix_instant& written,
                    nanoseconds uncertainty) noexcept
{
    state.rtc_set_valid = true;
    state.rtc_last_set = written;
    state.rtc_set_uncertainty = uncertainty;
}

result<rtc_frequency_estimate> estimate_rtc_frequency(const rtc_comparison& first,
                                                      const rtc_comparison& second,
                                                      nanoseconds rtc_resolution) noexcept
{
    const result<realtime_time> r1 = calendar::to_realtime(first.rtc);
    const result<realtime_time> r2 = calendar::to_realtime(second.rtc);
    if (!r1 || !r2 || rtc_resolution.count() < 0 || first.reference_error.count() < 0 ||
        second.reference_error.count() < 0)
    {
        return errc::invalid_argument;
    }
    const result<nanoseconds> d_ref =
        core::checked_sub(second.reference.time_since_epoch(), first.reference.time_since_epoch());
    const result<nanoseconds> d_rtc =
        core::checked_sub(r2.value().time_since_epoch(), r1.value().time_since_epoch());
    if (!d_ref || !d_rtc || d_ref.value().count() <= 0)
    {
        return errc::invalid_argument;
    }
    const result<nanoseconds> diff = core::checked_sub(d_rtc.value(), d_ref.value());
    if (!diff)
    {
        return errc::out_of_range;
    }
    const auto span_ns = static_cast<uint64_t>(d_ref.value().count());
    const result<int64_t> f =
        mul_div_checked(magnitude(diff.value().count()), k_scaled_ppb_per_unit, span_ns);
    const nanoseconds err = core::saturating_add(
        rtc_resolution, core::saturating_add(first.reference_error, second.reference_error));
    const result<int64_t> u =
        mul_div_checked(static_cast<uint64_t>(err.count()), k_scaled_ppb_per_unit, span_ns);
    if (!f || f.value() > k_max_scaled_ppb)
    {
        return errc::out_of_range;
    }
    rtc_frequency_estimate out{};
    out.frequency = frequency_offset{diff.value().count() < 0 ? -f.value() : f.value()};
    out.uncertainty = frequency_offset{u ? u.value() : INT64_MAX};
    return out;
}

} // namespace chronos::rtc
