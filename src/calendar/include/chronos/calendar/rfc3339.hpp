// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file rfc3339.hpp
/// @brief Strict, bounded parsing and formatting of RFC 3339 timestamps, RFC 9557 (IXDTF)
///        suffixes and selected ISO 8601 representations.
///
/// Sources: RFC 3339 (July 2002) section 5.6 grammar and 5.7 restrictions; RFC 9557 (April
/// 2024) sections 2-4. ISO 8601 itself is paywalled and was not consulted: parse_iso8601()
/// accepts only the commonly documented representations listed at its declaration, derived from
/// public summaries, and claims no ISO 8601 conformance.
///
/// Offsets (RFC 3339 section 4.3 as updated by RFC 9557 section 2): "Z" and "-00:00" both mean
/// "UTC is known, the local offset is unknown"; "+00:00" (any numeric offset) states a
/// preferred local offset. The parsers keep the three spellings apart so that formatting
/// round-trips exactly.
///
/// Leap seconds: ":60" is accepted only when the UTC time it denotes (local time minus the
/// offset) is 23:59:60, as RFC 3339 section 5.7 requires. Whether a leap second actually
/// occurred then is checked by to_utc(), which needs a leap_table.
///
/// All parsers are total: they read only inside the given span, never write outside caller
/// storage, run in time linear in the input, and either consume the whole input or fail.

#pragma once

#include "chronos/calendar/civil.hpp"
#include "chronos/calendar/instant.hpp"
#include "chronos/calendar/leap_table.hpp"
#include "chronos/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::calendar
{

// ── value types ─────────────────────────────────────────────────

enum class offset_kind : uint8_t
{
    none,       ///< No offset (ISO 8601 local time only); cannot be converted to an instant.
    z,          ///< "Z": UTC known, local offset unknown.
    minus_zero, ///< "-00:00": same meaning as Z (RFC 9557 section 2).
    numeric,    ///< "+hh:mm" / "-hh:mm" (including +00:00): preferred local offset.
};

struct utc_offset
{
    offset_kind kind{offset_kind::z};
    int16_t minutes{0}; ///< local - UTC; meaningful for numeric (0 otherwise). |minutes| < 1440.

    [[nodiscard]] constexpr bool local_offset_known() const noexcept
    {
        return kind == offset_kind::numeric;
    }
    [[nodiscard]] constexpr int32_t seconds() const noexcept
    {
        return kind == offset_kind::numeric ? int32_t{minutes} * 60 : 0;
    }
    [[nodiscard]] constexpr bool operator==(const utc_offset&) const noexcept = default;
};

/// @brief A parsed (or to-be-formatted) timestamp: local wall-clock fields plus offset.
struct date_time
{
    civil_time local{};
    utc_offset offset{};
    uint8_t fraction_digits{0};     ///< Fraction digits written in the input (at most 9 kept).
    bool fraction_truncated{false}; ///< Input had more than 9 digits; the excess was truncated.

    [[nodiscard]] constexpr bool operator==(const date_time&) const noexcept = default;
};

// ── RFC 3339 ────────────────────────────────────────────────────

struct rfc3339_options
{
    bool allow_space_separator{false}; ///< Accept ' ' for 'T' (RFC 3339 section 5.6 note).
    bool allow_lowercase{true};        ///< Accept 't' and 'z' (RFC 3339 section 5.6 note).
};

/// @brief Parse an RFC 3339 date-time (section 5.6) and nothing else.
/// @return errc::malformed for syntax errors, errc::invalid_argument for out-of-range fields
///         (month 13, Feb 30, offset hour 24, ":60" not at UTC 23:59).
[[nodiscard]] result<date_time> parse_rfc3339(std::span<const char> text,
                                              const rfc3339_options& options = {}) noexcept;

// ── RFC 9557 (IXDTF) ────────────────────────────────────────────

/// @brief One suffix tag; key/value view the parsed text.
struct ixdtf_tag
{
    std::span<const char> key{};
    std::span<const char> value{};
    bool critical{false};
};

/// @brief The optional leading time-zone suffix: an IANA name or a numeric offset.
struct ixdtf_time_zone
{
    bool present{false};
    bool critical{false};
    bool is_offset{false};
    std::span<const char> name{}; ///< Name or offset text as written.
    int16_t offset_minutes{0};    ///< When is_offset.
};

/// @brief Caller hook deciding whether the application can process a critical tag/name
///        ("understands" it in the sense of RFC 9557 section 3.3). Must not throw or block.
using ixdtf_tag_check = bool (*)(void* context, const ixdtf_tag& tag) noexcept;
using ixdtf_zone_check = bool (*)(void* context, std::span<const char> name) noexcept;

inline constexpr std::size_t k_max_ixdtf_tags = 32;

struct ixdtf_options
{
    rfc3339_options base{};
    ixdtf_tag_check understands_tag{nullptr};   ///< null: no critical tag is understood.
    ixdtf_zone_check understands_zone{nullptr}; ///< null: no critical zone name is understood.
    void* context{nullptr};
    /// Keys starting with '_' are experimental and MUST be rejected unless configured
    /// (RFC 9557 section 3.2).
    bool allow_experimental_keys{false};
};

/// @brief Suffix information returned by parse_ixdtf(). Tags are stored into caller storage;
///        elective tags beyond its capacity are counted in tags_dropped (they may be ignored
///        per RFC 9557 section 3.3); critical tags are always checked.
struct ixdtf_suffix
{
    ixdtf_time_zone time_zone{};
    std::span<ixdtf_tag> storage{};
    std::size_t tag_count{0};
    std::size_t tags_dropped{0};
    bool offset_inconsistent{false}; ///< Elective numeric zone disagrees with the offset.

    /// @brief First stored tag with @p key (RFC 9557: the first of duplicate elective keys
    ///        wins). Returns nullptr if absent.
    [[nodiscard]] const ixdtf_tag* find(std::span<const char> key) const noexcept;
};

/// @brief Parse an RFC 9557 date-time-ext: an RFC 3339 date-time plus optional suffix.
///
/// Rejection rules (errc::rejected): a critical zone name the caller does not understand; a
/// critical numeric zone inconsistent with a numeric offset; a critical tag the caller does not
/// understand; a key that appears more than once with different values when any occurrence is
/// critical; an experimental key without allow_experimental_keys; more than
/// k_max_ixdtf_tags tags. Syntax errors are errc::malformed. @p suffix views @p text.
[[nodiscard]] result<date_time> parse_ixdtf(std::span<const char> text, ixdtf_suffix& suffix,
                                            const ixdtf_options& options = {}) noexcept;

// ── ISO 8601 (selected representations) ─────────────────────────

struct iso8601_options
{
    bool allow_space_separator{false};
    bool require_offset{false}; ///< Reject local times without an offset.
};

/// @brief Parse a date and time in one of these ISO 8601 forms (as documented publicly):
/// * date, extended: YYYY-MM-DD, YYYY-DDD (ordinal), YYYY-Www-D (week date), and the expanded
///   year form +/-Y{4..13} followed by an extended date;
/// * date, basic: YYYYMMDD, YYYYDDD, YYYYWwwD;
/// * 'T' (or 't', or ' ' if allowed), then time hh:mm[:ss[(.|,)f+]] (extended) or
///   hhmm[ss[(.|,)f+]] (basic), matching the date's format; seconds may be 60 as in RFC 3339;
/// * optional offset Z | +/-hh:mm | +/-hh (extended) or Z | +/-hhmm | +/-hh (basic); "-00:00"
///   is accepted as offset_kind::minus_zero.
/// Not supported: reduced-precision dates, fractions of hours/minutes, 24:00, durations,
/// intervals, recurring times.
[[nodiscard]] result<date_time> parse_iso8601(std::span<const char> text,
                                              const iso8601_options& options = {}) noexcept;

/// @brief Parse a date alone in any of the date forms accepted by parse_iso8601().
[[nodiscard]] result<civil_date> parse_iso8601_date(std::span<const char> text) noexcept;

// ── formatting ──────────────────────────────────────────────────

/// Longest output of format_rfc3339() with every option enabled.
inline constexpr std::size_t k_max_formatted_length = 48;

struct format_options
{
    /// -1: shortest exact fraction (trailing zeros removed, none if zero); 0..9: fixed digits
    /// (truncated toward zero).
    int8_t fraction_digits{-1};
    bool expanded_year{false};   ///< Years outside 0000..9999 as ISO 8601 +/-YYYYYY (not RFC 3339).
    bool allow_no_offset{false}; ///< Format offset_kind::none as local time (not RFC 3339).
};

/// @brief Format @p t into @p out (no terminating NUL).
/// @return Characters written; errc::no_resources if @p out is too small (nothing useful is
///         written), errc::out_of_range for a year outside 0000..9999 without expanded_year,
///         errc::invalid_argument for invalid fields or options.
[[nodiscard]] result<std::size_t> format_rfc3339(std::span<char> out, const date_time& t,
                                                 const format_options& options = {}) noexcept;

// ── conversions ─────────────────────────────────────────────────

/// @brief Timestamp of POSIX instant @p t at @p offset (kind none is rejected).
[[nodiscard]] result<date_time> make_date_time(const posix_instant& t, utc_offset offset) noexcept;

/// @brief Timestamp of UTC instant @p t at @p offset; a leap second is named hh:mm:60.
[[nodiscard]] result<date_time> make_date_time(const leap_table& table, const utc_instant& t,
                                               utc_offset offset) noexcept;

/// @brief POSIX instant of @p t. A ":60" second is mapped by @p mapping without consulting a
///        leap table (the parser already checked it is at UTC 23:59).
/// @return errc::invalid_state for offset_kind::none.
[[nodiscard]] result<posix_instant> to_posix(const date_time& t,
                                             leap_mapping mapping = leap_mapping::clamp) noexcept;

/// @brief UTC instant of @p t, verifying any ":60" against @p table.
[[nodiscard]] result<utc_instant> to_utc(const leap_table& table, const date_time& t) noexcept;

} // namespace chronos::calendar
