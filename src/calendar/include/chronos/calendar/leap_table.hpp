// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file leap_table.hpp
/// @brief Caller-owned leap-second table and the UTC <-> TAI <-> POSIX conversions built on it.
///
/// A table is a view of caller-provided entries (no copy, no allocation) plus two metadata
/// instants from the source file: when it was last updated and when it expires. Each entry says
/// "from this POSIX instant (a UTC midnight) on, TAI - UTC is N seconds". The first entry is
/// the baseline: in IERS/IANA files it is 1972-01-01, TAI - UTC = 10 s, and with that baseline
/// utc_instant equals std::chrono::utc_clock's count.
///
/// Semantics (all conservative; nothing is guessed):
/// * Empty table (no leap data) -> errc::unsynchronised.
/// * An instant at or after expires() -> errc::stale: a leap second may have been announced
///   that the table does not know about. Instants before expires() convert normally even if the
///   table has expired relative to the current date.
/// * TAI before the first entry -> errc::out_of_range (TAI - UTC was not an integer before
///   1972; std::chrono extrapolates 10 s there, Chronos does not). POSIX <-> UTC before the
///   first entry is the identity, as for std::chrono::utc_clock.
/// * Inside a positive leap second (23:59:60) POSIX has no name for the instant; the caller
///   picks a leap_mapping. The POSIX second skipped by a negative leap second (23:59:59) has
///   no UTC instant and converts to errc::out_of_range.
///
/// Thread/ISR: all functions are const, re-entrant and allocation-free; the entries must
/// outlive the table and not change while in use.

#pragma once

#include "chronos/calendar/civil.hpp"
#include "chronos/calendar/instant.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace chronos::calendar
{

/// @brief One TAI - UTC step: from POSIX second @ref effective (a UTC midnight) on,
///        TAI - UTC = @ref tai_minus_utc.
struct leap_entry
{
    int64_t effective{0};
    int16_t tai_minus_utc{0};

    [[nodiscard]] constexpr bool operator==(const leap_entry&) const noexcept = default;
};

/// @brief How a UTC instant inside a positive leap second maps to POSIX time.
enum class leap_mapping : uint8_t
{
    clamp,  ///< Last representable POSIX value before the insertion (23:59:59.999999999), as
            ///< std::chrono::utc_clock::to_sys. Keeps POSIX time non-decreasing.
    repeat, ///< 23:59:59 plus the same fraction (POSIX second replayed, as a stepped kernel
            ///< clock shows it).
    reject, ///< errc::out_of_range.
};

/// @brief Result of locating a UTC count on the POSIX scale.
struct utc_location
{
    int64_t posix_seconds{0}; ///< POSIX second; for a leap second, the following midnight.
    bool in_leap_second{false};
};

class leap_table
{
public:
    /// Bound on |entry effective time| (about 146 billion years) that keeps all internal
    /// arithmetic free of overflow.
    static constexpr int64_t k_max_effective = int64_t{1} << 62;

    // ── construction ────────────────────────────────────────────

    /// @brief Empty table: every conversion that needs leap data returns errc::unsynchronised.
    constexpr leap_table() noexcept = default;

    /// @brief Validate and wrap caller-owned entries.
    /// @param entries Strictly increasing, each at a UTC midnight, consecutive offsets differing
    ///        by exactly +/-1 s. Must outlive the table.
    /// @param updated POSIX second the source was last updated (0 if unknown).
    /// @param expires POSIX second after which the table no longer vouches for leap seconds;
    ///        must be later than the last entry.
    /// @return errc::invalid_argument when any rule is violated or @p entries is empty.
    [[nodiscard]] static constexpr result<leap_table>
    create(std::span<const leap_entry> entries, int64_t updated, int64_t expires) noexcept
    {
        if (entries.empty())
        {
            return errc::invalid_argument;
        }
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            if (detail::floor_mod(entries[i].effective, k_seconds_per_day) != 0 ||
                entries[i].effective > k_max_effective || entries[i].effective < -k_max_effective)
            {
                return errc::invalid_argument;
            }
            if (i > 0)
            {
                const int delta = entries[i].tai_minus_utc - entries[i - 1].tai_minus_utc;
                if (entries[i].effective <= entries[i - 1].effective || (delta != 1 && delta != -1))
                {
                    return errc::invalid_argument;
                }
            }
        }
        if (expires <= entries.back().effective || (updated != 0 && updated > expires))
        {
            return errc::invalid_argument;
        }
        leap_table t;
        t.m_entries = entries;
        t.m_updated = updated;
        t.m_expires = expires;
        return t;
    }

    // ── metadata ────────────────────────────────────────────────

    [[nodiscard]] constexpr bool empty() const noexcept
    {
        return m_entries.empty();
    }
    [[nodiscard]] constexpr std::span<const leap_entry> entries() const noexcept
    {
        return m_entries;
    }
    [[nodiscard]] constexpr int64_t updated() const noexcept
    {
        return m_updated;
    }
    [[nodiscard]] constexpr int64_t expires() const noexcept
    {
        return m_expires;
    }
    /// @brief True when @p now is at or after the expiry: replace the table.
    [[nodiscard]] constexpr bool expired(const posix_instant& now) const noexcept
    {
        return now.seconds >= m_expires;
    }

    // ── POSIX ───────────────────────────────────────────────────

    /// @return TAI - UTC in effect at POSIX instant @p t.
    [[nodiscard]] constexpr result<int16_t> tai_minus_utc(const posix_instant& t) const noexcept
    {
        const errc e = check_posix(t.seconds);
        if (e != errc::ok)
        {
            return e;
        }
        const std::size_t i = index_at(t.seconds);
        if (i == k_none)
        {
            return errc::out_of_range;
        }
        return m_entries[i].tai_minus_utc;
    }

    /// @brief Leap second scheduled at the end of the UTC day containing @p t.
    /// @return errc::stale when the day ends at or after expires().
    [[nodiscard]] constexpr result<leap_indicator>
    leap_at_end_of_day(const posix_instant& t) const noexcept
    {
        if (empty())
        {
            return errc::unsynchronised;
        }
        const int64_t day = detail::floor_div(t.seconds, k_seconds_per_day);
        // Stale when the day ends at or after the expiry: day + 1 >= ceil(expires / 86400).
        if (day >= detail::floor_div(m_expires - 1, k_seconds_per_day))
        {
            return errc::stale;
        }
        const int64_t midnight = (day + 1) * k_seconds_per_day;
        for (std::size_t i = 1; i < m_entries.size(); ++i)
        {
            if (m_entries[i].effective == midnight)
            {
                return (m_entries[i].tai_minus_utc > m_entries[i - 1].tai_minus_utc)
                           ? leap_indicator::insert
                           : leap_indicator::remove;
            }
        }
        return leap_indicator::none;
    }

    // ── POSIX <-> UTC ───────────────────────────────────────────

    [[nodiscard]] constexpr result<utc_instant> to_utc(const posix_instant& t) const noexcept
    {
        const errc e = check_posix(t.seconds);
        if (e != errc::ok)
        {
            return e;
        }
        const std::size_t i = index_at(t.seconds);
        if (i == k_none)
        {
            return utc_instant{t.seconds, t.nanoseconds};
        }
        // POSIX second skipped by a negative leap second at the next entry.
        const std::size_t n = i + 1;
        if (n < m_entries.size() && m_entries[n].tai_minus_utc < m_entries[i].tai_minus_utc &&
            t.seconds == m_entries[n].effective - 1)
        {
            return errc::out_of_range;
        }
        return rebase<utc_scale>(t, accumulated(i));
    }

    /// @brief Locate a UTC count on the POSIX scale without applying a leap_mapping.
    [[nodiscard]] constexpr result<utc_location> locate(int64_t utc_seconds) const noexcept
    {
        if (empty())
        {
            return errc::unsynchronised;
        }
        // Largest entry whose UTC start is <= utc_seconds.
        std::size_t lo = 0;
        std::size_t hi = m_entries.size();
        while (lo < hi)
        {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (utc_start(mid) <= utc_seconds)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        utc_location loc{};
        if (lo == 0)
        {
            loc.posix_seconds = utc_seconds;
        }
        else
        {
            const std::size_t i = lo - 1;
            if (detail::add_overflows(utc_seconds, -accumulated(i)))
            {
                return errc::overflow;
            }
            loc.posix_seconds = utc_seconds - accumulated(i);
            const std::size_t n = i + 1;
            if (n < m_entries.size() && m_entries[n].tai_minus_utc > m_entries[i].tai_minus_utc &&
                loc.posix_seconds == m_entries[n].effective)
            {
                loc.in_leap_second = true;
            }
        }
        if (loc.posix_seconds >= m_expires)
        {
            return errc::stale;
        }
        return loc;
    }

    [[nodiscard]] constexpr result<posix_instant>
    to_posix(const utc_instant& t, leap_mapping mapping = leap_mapping::clamp) const noexcept
    {
        const result<utc_location> loc = locate(t.seconds);
        if (!loc)
        {
            return loc.error();
        }
        if (!loc.value().in_leap_second)
        {
            return posix_instant{loc.value().posix_seconds, t.nanoseconds};
        }
        switch (mapping)
        {
            case leap_mapping::clamp:
                return posix_instant{loc.value().posix_seconds - 1,
                                     static_cast<uint32_t>(k_ns_per_s - 1)};
            case leap_mapping::repeat:
                return posix_instant{loc.value().posix_seconds - 1, t.nanoseconds};
            case leap_mapping::reject: break;
        }
        return errc::out_of_range;
    }

    // ── UTC <-> TAI ─────────────────────────────────────────────

    [[nodiscard]] constexpr result<tai_instant> to_tai(const utc_instant& t) const noexcept
    {
        if (empty())
        {
            return errc::unsynchronised;
        }
        if (t.seconds < m_entries.front().effective)
        {
            return errc::out_of_range;
        }
        const result<utc_location> loc = locate(t.seconds);
        if (!loc)
        {
            return loc.error();
        }
        return rebase<tai_scale>(t, m_entries.front().tai_minus_utc);
    }

    [[nodiscard]] constexpr result<utc_instant> to_utc(const tai_instant& t) const noexcept
    {
        if (empty())
        {
            return errc::unsynchronised;
        }
        const result<utc_instant> u =
            rebase<utc_scale>(t, -int64_t{m_entries.front().tai_minus_utc});
        if (!u)
        {
            return u.error();
        }
        if (u.value().seconds < m_entries.front().effective)
        {
            return errc::out_of_range;
        }
        const result<utc_location> loc = locate(u.value().seconds);
        if (!loc)
        {
            return loc.error();
        }
        return u;
    }

    // ── POSIX <-> TAI ───────────────────────────────────────────

    [[nodiscard]] constexpr result<tai_instant> to_tai(const posix_instant& t) const noexcept
    {
        const result<utc_instant> u = to_utc(t);
        if (!u)
        {
            return u.error();
        }
        return to_tai(u.value());
    }

    [[nodiscard]] constexpr result<posix_instant>
    to_posix(const tai_instant& t, leap_mapping mapping = leap_mapping::clamp) const noexcept
    {
        const result<utc_instant> u = to_utc(t);
        if (!u)
        {
            return u.error();
        }
        return to_posix(u.value(), mapping);
    }

    // ── civil UTC (names 23:59:60) ──────────────────────────────

    /// @brief UTC count of civil time @p t observed at UTC offset @p offset_s. second == 60 is
    ///        accepted exactly where the table has a positive leap second (local time shifted
    ///        by the offset, so 23:59:60Z is 00:59:60+01:00).
    /// @return errc::out_of_range for :60 where no leap second occurred, errc::stale beyond
    ///         expiry, errc::invalid_argument for invalid fields.
    [[nodiscard]] constexpr result<utc_instant> to_utc(const civil_time& t,
                                                       int32_t offset_s = 0) const noexcept
    {
        if (t.second != 60U)
        {
            const result<posix_instant> p = calendar::to_posix(t, offset_s);
            if (!p)
            {
                return p.error();
            }
            return to_utc(p.value());
        }
        if (!is_valid(t, true))
        {
            return errc::invalid_argument;
        }
        civil_time before = t;
        before.second = 59;
        const result<posix_instant> p = calendar::to_posix(before, offset_s);
        if (!p)
        {
            return p.error();
        }
        if (empty())
        {
            return errc::unsynchronised;
        }
        const int64_t next = p.value().seconds + 1;
        if (next >= m_expires)
        {
            return errc::stale;
        }
        for (std::size_t i = 1; i < m_entries.size(); ++i)
        {
            if (m_entries[i].effective == next &&
                m_entries[i].tai_minus_utc > m_entries[i - 1].tai_minus_utc)
            {
                return utc_instant{next + accumulated(i) - 1, t.nanosecond};
            }
        }
        return errc::out_of_range;
    }

    /// @brief Civil time of UTC count @p t at UTC offset @p offset_s; a leap second is named
    ///        hh:mm:60 (23:59:60 at offset 0).
    [[nodiscard]] constexpr result<civil_time> to_civil(const utc_instant& t,
                                                        int32_t offset_s = 0) const noexcept
    {
        const result<utc_location> loc = locate(t.seconds);
        if (!loc)
        {
            return loc.error();
        }
        if (!loc.value().in_leap_second)
        {
            return calendar::to_civil(posix_instant{loc.value().posix_seconds, t.nanoseconds},
                                      offset_s);
        }
        result<civil_time> c = calendar::to_civil(
            posix_instant{loc.value().posix_seconds - 1, t.nanoseconds}, offset_s);
        if (!c)
        {
            return c.error();
        }
        civil_time v = c.value();
        v.second = 60;
        return v;
    }

private:
    static constexpr std::size_t k_none = static_cast<std::size_t>(-1);

    [[nodiscard]] constexpr errc check_posix(int64_t s) const noexcept
    {
        if (empty())
        {
            return errc::unsynchronised;
        }
        if (s >= m_expires)
        {
            return errc::stale;
        }
        return errc::ok;
    }

    /// Index of the entry in effect at POSIX second @p s, or k_none before the first entry.
    [[nodiscard]] constexpr std::size_t index_at(int64_t s) const noexcept
    {
        std::size_t lo = 0;
        std::size_t hi = m_entries.size();
        while (lo < hi)
        {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (m_entries[mid].effective <= s)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        return lo == 0 ? k_none : lo - 1;
    }

    /// Leap seconds accumulated since the baseline entry, in effect from entry @p i.
    [[nodiscard]] constexpr int64_t accumulated(std::size_t i) const noexcept
    {
        return int64_t{m_entries[i].tai_minus_utc} - m_entries.front().tai_minus_utc;
    }

    /// UTC count at which entry @p i takes effect.
    [[nodiscard]] constexpr int64_t utc_start(std::size_t i) const noexcept
    {
        return m_entries[i].effective + accumulated(i);
    }

    std::span<const leap_entry> m_entries{};
    int64_t m_updated{0};
    int64_t m_expires{0};
};

} // namespace chronos::calendar
