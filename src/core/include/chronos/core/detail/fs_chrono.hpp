// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file fs_chrono.hpp
/// @brief Minimal duration / time_point for CHRONOS_FREESTANDING builds.
///
/// libstdc++ 13 marks <chrono> hosted-only. This shim preserves the Chronos duration and
/// time_point surface (count, epoch, arithmetic, comparisons, cross-period conversion) without
/// pulling iostreams or allocators. Hosted builds keep using std::chrono via time.hpp.

#pragma once

#include <cstdint>
#include <limits>
#include <ratio>
#include <type_traits>

namespace chronos::detail
{

template <typename Rep, typename Period = std::ratio<1>>
class duration
{
public:
    using rep = Rep;
    using period = Period;

    constexpr duration() noexcept = default;

    template <typename Rep2,
              typename = std::enable_if_t<std::is_convertible_v<Rep2, rep> &&
                                          !std::is_same_v<duration, std::decay_t<Rep2>>>>
    constexpr explicit duration(const Rep2& r) noexcept : m_rep(static_cast<rep>(r))
    {
    }

    template <typename Rep2, typename Period2>
    constexpr duration(const duration<Rep2, Period2>& d) noexcept
        : m_rep(static_cast<rep>(convert_count<Period2>(d.count())))
    {
    }

    [[nodiscard]] constexpr rep count() const noexcept
    {
        return m_rep;
    }

    [[nodiscard]] static constexpr duration zero() noexcept
    {
        return duration{rep{0}};
    }
    [[nodiscard]] static constexpr duration min() noexcept
    {
        return duration{std::numeric_limits<rep>::min()};
    }
    [[nodiscard]] static constexpr duration max() noexcept
    {
        return duration{std::numeric_limits<rep>::max()};
    }

    [[nodiscard]] constexpr duration operator+() const noexcept
    {
        return *this;
    }
    [[nodiscard]] constexpr duration operator-() const noexcept
    {
        return duration{static_cast<rep>(-m_rep)};
    }

    constexpr duration& operator+=(const duration& d) noexcept
    {
        m_rep = static_cast<rep>(m_rep + d.m_rep);
        return *this;
    }
    constexpr duration& operator-=(const duration& d) noexcept
    {
        m_rep = static_cast<rep>(m_rep - d.m_rep);
        return *this;
    }

    [[nodiscard]] friend constexpr duration operator+(duration a, const duration& b) noexcept
    {
        return a += b;
    }
    [[nodiscard]] friend constexpr duration operator-(duration a, const duration& b) noexcept
    {
        return a -= b;
    }

    [[nodiscard]] friend constexpr bool operator==(const duration& a, const duration& b) noexcept
    {
        return a.m_rep == b.m_rep;
    }
    [[nodiscard]] friend constexpr bool operator!=(const duration& a, const duration& b) noexcept
    {
        return !(a == b);
    }
    [[nodiscard]] friend constexpr bool operator<(const duration& a, const duration& b) noexcept
    {
        return a.m_rep < b.m_rep;
    }
    [[nodiscard]] friend constexpr bool operator>(const duration& a, const duration& b) noexcept
    {
        return b < a;
    }
    [[nodiscard]] friend constexpr bool operator<=(const duration& a, const duration& b) noexcept
    {
        return !(b < a);
    }
    [[nodiscard]] friend constexpr bool operator>=(const duration& a, const duration& b) noexcept
    {
        return !(a < b);
    }

private:
    template <typename FromPeriod>
    [[nodiscard]] static constexpr auto convert_count(auto from_count) noexcept
    {
        using cf = std::ratio_divide<FromPeriod, Period>;
        return from_count * cf::num / cf::den;
    }

    rep m_rep{};
};

template <typename Clock, typename Duration = duration<int64_t, std::nano>>
class time_point
{
public:
    using clock = Clock;
    using duration = Duration;
    using rep = typename duration::rep;
    using period = typename duration::period;

    constexpr time_point() noexcept = default;
    constexpr explicit time_point(const duration& d) noexcept : m_d(d) {}

    [[nodiscard]] constexpr duration time_since_epoch() const noexcept
    {
        return m_d;
    }

    constexpr time_point& operator+=(const duration& d) noexcept
    {
        m_d += d;
        return *this;
    }
    constexpr time_point& operator-=(const duration& d) noexcept
    {
        m_d -= d;
        return *this;
    }

    [[nodiscard]] friend constexpr time_point operator+(time_point t, const duration& d) noexcept
    {
        return t += d;
    }
    [[nodiscard]] friend constexpr time_point operator+(const duration& d, time_point t) noexcept
    {
        return t += d;
    }
    [[nodiscard]] friend constexpr time_point operator-(time_point t, const duration& d) noexcept
    {
        return t -= d;
    }
    [[nodiscard]] friend constexpr duration operator-(const time_point& a,
                                                     const time_point& b) noexcept
    {
        return a.m_d - b.m_d;
    }

    [[nodiscard]] friend constexpr bool operator==(const time_point& a,
                                                   const time_point& b) noexcept
    {
        return a.m_d == b.m_d;
    }
    [[nodiscard]] friend constexpr bool operator!=(const time_point& a,
                                                   const time_point& b) noexcept
    {
        return !(a == b);
    }
    [[nodiscard]] friend constexpr bool operator<(const time_point& a, const time_point& b) noexcept
    {
        return a.m_d < b.m_d;
    }
    [[nodiscard]] friend constexpr bool operator>(const time_point& a, const time_point& b) noexcept
    {
        return b < a;
    }
    [[nodiscard]] friend constexpr bool operator<=(const time_point& a,
                                                   const time_point& b) noexcept
    {
        return !(b < a);
    }
    [[nodiscard]] friend constexpr bool operator>=(const time_point& a,
                                                   const time_point& b) noexcept
    {
        return !(a < b);
    }

private:
    duration m_d{};
};

} // namespace chronos::detail
