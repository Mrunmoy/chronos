// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/nmea_time.hpp"

#include "chronos/core/detail/civil.hpp"

namespace chronos::gnss
{
namespace
{

constexpr int64_t k_ns_per_s = 1'000'000'000;

[[nodiscard]] uint32_t second_of_day(const nmea::time_of_day& t) noexcept
{
    return uint32_t{t.hour} * 3600U + uint32_t{t.minute} * 60U + uint32_t{t.second};
}

[[nodiscard]] fix_validity rmc_validity(const nmea::rmc_data& r) noexcept
{
    if (r.mode != '\0')
    {
        const bool ok = r.mode == 'A' || r.mode == 'D' || r.mode == 'F' || r.mode == 'R' ||
                        r.mode == 'P';
        return (ok && r.status == 'A') ? fix_validity::valid : fix_validity::invalid;
    }
    return (r.status == 'A') ? fix_validity::valid : fix_validity::invalid;
}

[[nodiscard]] fix_validity gga_validity(uint8_t quality) noexcept
{
    return (quality >= 1U && quality <= 5U) ? fix_validity::valid : fix_validity::invalid;
}

} // namespace

fix_validity nmea_time_source::correlated(uint32_t sod, monotonic_time received) const noexcept
{
    if (!m_status.present || m_status.second_of_day != sod ||
        received - m_status.received > m_config.status_max_age ||
        m_status.received - received > m_config.status_max_age)
    {
        return fix_validity::unknown;
    }
    return m_status.validity;
}

fix_validity nmea_time_source::gsa_veto(fix_validity v, monotonic_time received) const noexcept
{
    if (m_gsa.present && m_gsa.validity == fix_validity::invalid &&
        received - m_gsa.received <= m_config.status_max_age &&
        m_gsa.received - received <= m_config.status_max_age)
    {
        return fix_validity::invalid;
    }
    return v;
}

result<time_message> nmea_time_source::make(int64_t year, uint32_t month, uint32_t day,
                                            const nmea::time_of_day& t, fix_validity v,
                                            message_origin origin,
                                            monotonic_time received) noexcept
{
    if (!core::detail::is_valid_date(year, month, day) ||
        (t.second == 60U && (t.hour != 23U || t.minute != 59U)))
    {
        ++m_counters.rejected_labels;
        return errc::rejected;
    }
    const bool leap_label = t.second == 60U;
    int64_t secs = core::detail::days_from_civil(year, month, day) * core::detail::k_seconds_per_day +
                   int64_t{t.hour} * 3600 + int64_t{t.minute} * 60 +
                   int64_t{leap_label ? 59 : t.second};
    const int64_t frac = int64_t{t.nanosecond};
    const int64_t tol = m_config.max_fraction.count();
    if (frac > tol)
    {
        if (frac < k_ns_per_s - tol || leap_label)
        {
            ++m_counters.rejected_labels;
            return errc::rejected;
        }
        ++secs;
    }
    // realtime_time is int64 nanoseconds since 1970: labels outside [1970, 2262-04-11] are not
    // representable (and pre-1970 labels are receiver faults).
    if (secs < 0 || secs > INT64_MAX / k_ns_per_s - 1)
    {
        ++m_counters.rejected_labels;
        return errc::rejected;
    }
    time_message m;
    m.received = received;
    m.utc = realtime_time{nanoseconds{secs * k_ns_per_s}};
    m.leap_second_label = leap_label;
    m.validity = v;
    m.origin = origin;
    ++m_counters.messages;
    return m;
}

result<time_message> nmea_time_source::on_sentence(const nmea::sentence& s,
                                                   monotonic_time received) noexcept
{
    ++m_counters.sentences;
    switch (s.type)
    {
    case nmea::sentence_type::gsa:
        m_gsa = status_record{true,
                              s.gsa.fix_mode == 1U ? fix_validity::invalid : fix_validity::valid,
                              0U, received};
        return errc::unavailable;
    case nmea::sentence_type::gga:
        if (s.gga.has_time)
        {
            m_status = status_record{true, gga_validity(s.gga.quality),
                                     second_of_day(s.gga.time), received};
        }
        return errc::unavailable;
    case nmea::sentence_type::rmc:
    {
        const fix_validity v = rmc_validity(s.rmc);
        if (s.rmc.has_time)
        {
            m_status = status_record{true, v, second_of_day(s.rmc.time), received};
        }
        if (m_config.carrier != nmea::sentence_type::rmc || !s.rmc.has_time || !s.rmc.has_date)
        {
            return errc::unavailable;
        }
        const int64_t pivot = m_config.century_pivot_year;
        const int64_t year = pivot + core::detail::floor_mod(int64_t{s.rmc.year2} - pivot, 100);
        return make(year, s.rmc.month, s.rmc.day, s.rmc.time, gsa_veto(v, received),
                    message_origin::nmea_rmc, received);
    }
    case nmea::sentence_type::zda:
        if (m_config.carrier != nmea::sentence_type::zda || !s.zda.has_time || !s.zda.has_date)
        {
            return errc::unavailable;
        }
        return make(s.zda.year, s.zda.month, s.zda.day, s.zda.time,
                    gsa_veto(correlated(second_of_day(s.zda.time), received), received),
                    message_origin::nmea_zda, received);
    }
    return errc::unavailable;
}

result<time_message> nmea_time_source::push(char c, monotonic_time received) noexcept
{
    if (m_framer.push(c, received) != nmea::framer::event::sentence)
    {
        return errc::unavailable;
    }
    const result<nmea::sentence> s = nmea::parse(m_framer.sentence_text());
    if (!s.has_value())
    {
        switch (s.error())
        {
        case errc::rejected: ++m_counters.checksum_errors; break;
        case errc::not_supported: ++m_counters.unsupported; break;
        default: ++m_counters.malformed; break;
        }
        return errc::unavailable;
    }
    const result<time_message> m = on_sentence(s.value(), m_framer.sentence_received());
    return m.has_value() ? m : result<time_message>{errc::unavailable};
}

} // namespace chronos::gnss
