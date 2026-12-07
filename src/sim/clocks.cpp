// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/clocks.hpp"

#include "chronos/sim/random.hpp"

namespace chronos::sim
{
namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;

} // namespace

reference_clock::reference_clock(engine& eng, const reference_clock_config& config) noexcept
    : m_engine(eng)
    , m_config(config)
    , m_tai_minus_utc(config.tai_minus_utc_s)
    , m_quality(config.quality)
{
}

int64_t reference_clock::rate_term(int64_t t_ns) const noexcept
{
    return static_cast<int64_t>(static_cast<int128>(t_ns - m_rate_since) * m_rate_ppb / k_ns_per_s);
}

void reference_clock::fold_rate() noexcept
{
    const int64_t now = m_engine.now().time_since_epoch().count();
    m_step_offset += rate_term(now);
    m_rate_since = now;
}

nanoseconds reference_clock::fault_offset() const noexcept
{
    return nanoseconds{m_step_offset + rate_term(m_engine.now().time_since_epoch().count())};
}

realtime_time reference_clock::to_realtime(monotonic_time t) const noexcept
{
    const int64_t t_ns = t.time_since_epoch().count();
    return m_config.utc_at_start +
           nanoseconds{t_ns + m_step_offset + m_leap_offset + rate_term(t_ns)};
}

realtime_time reference_clock::realtime_now() const noexcept
{
    return to_realtime(monotonic_now());
}

nanoseconds reference_clock::stamp_at(true_time t)
{
    return to_realtime(monotonic_time{t.time_since_epoch()}).time_since_epoch();
}

clock_quality reference_clock::quality() const noexcept
{
    clock_quality q = m_quality;
    q.leap = m_leap;
    q.tai_offset_valid = true;
    q.tai_offset_s = m_tai_minus_utc;
    return q;
}

void reference_clock::schedule_step(true_time at, nanoseconds delta)
{
    m_engine.schedule_at(at, [this, delta] { m_step_offset += delta.count(); }, -1);
}

void reference_clock::schedule_rate_error(true_time at, int64_t ppb)
{
    m_engine.schedule_at(
        at,
        [this, ppb]
        {
            fold_rate();
            m_rate_ppb = ppb;
        },
        -1);
}

void reference_clock::schedule_leap(true_time announce, true_time at, leap_indicator kind)
{
    if (kind != leap_indicator::insert && kind != leap_indicator::remove)
    {
        fatal("reference_clock::schedule_leap: kind must be insert or remove");
    }
    if (at < announce)
    {
        fatal("reference_clock::schedule_leap: leap before its announcement");
    }
    m_engine.schedule_at(announce, [this, kind] { m_leap = kind; }, -1);
    m_engine.schedule_at(
        at,
        [this, kind]
        {
            if (kind == leap_indicator::insert)
            {
                m_leap_offset -= k_ns_per_s;
                ++m_tai_minus_utc;
            }
            else
            {
                m_leap_offset += k_ns_per_s;
                --m_tai_minus_utc;
            }
            m_leap = leap_indicator::none;
        },
        -1);
}

void reference_clock::schedule_quality(true_time at, const clock_quality& q)
{
    m_engine.schedule_at(at, [this, q] { m_quality = q; }, -1);
}

} // namespace chronos::sim
