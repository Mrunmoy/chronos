// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file nmea.hpp
/// @brief Bounded NMEA-0183-style sentence framer and strict parser for the timing-relevant
///        sentences RMC, ZDA, GGA and GSA.
///
/// Derived from gpsd's public documentation (www/NMEA.adoc as published at gpsd.io/NMEA.html,
/// last updated 2026-12-06, gpsd commit 9d47b43822a3) and gpsd's test logs; NOT verified
/// against the NMEA 0183 standard text, which was not acquired. No conformance is claimed.
///
/// Framing rules used (gpsd NMEA.adoc "NMEA Encoding Conventions"):
/// - sentence = '$' tag {',' field} '*' hh CR LF; at most 82 bytes including '$' and CR LF;
/// - checksum = 8-bit XOR of every byte between '$' and '*' exclusive, two hex digits, mandatory.
/// Decisions where the source is silent or permissive (conservative choices):
/// - a bare LF terminator is accepted (CR LF counted for the length limit either way);
/// - checksum hex digits are accepted in either case;
/// - bytes outside 0x20..0x7E abort the sentence; '^' escapes are not decoded (no supported
///   field may contain them, so they make the sentence malformed);
/// - every field of a supported sentence is syntax-checked, including fields Chronos does not
///   use (position, speed, DOP); field-count ranges are taken from gpsd's documented variants
///   and gpsd test logs (e.g. GGA with 12..15 fields, GSA with an optional NMEA 4.11 system ID).
///
/// Talker IDs accepted: GP (GPS), GN (combined GNSS), GL (GLONASS), GA (Galileo), BD and GB
/// (BeiDou; gpsd documents both). Other talkers and sentence types return errc::not_supported.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::gnss::nmea
{

/// Maximum sentence length including '$' and CR LF.
inline constexpr std::size_t k_max_sentence = 82;
/// Maximum text handed to parse(): '$' .. checksum, without CR LF.
inline constexpr std::size_t k_max_text = k_max_sentence - 2;

enum class talker : uint8_t
{
    gp,
    gn,
    gl,
    ga,
    bd,
    gb,
};

enum class sentence_type : uint8_t
{
    rmc,
    zda,
    gga,
    gsa,
};

/// @brief UTC time of day as transmitted (second may be 60 during a leap second).
struct time_of_day
{
    uint8_t hour{0};
    uint8_t minute{0};
    uint8_t second{0};
    uint32_t nanosecond{0};
    uint8_t fraction_digits{0}; ///< Digits after the decimal point as transmitted (0..9).
};

/// @brief RMC: recommended minimum data. Only timing-relevant fields are retained.
struct rmc_data
{
    bool has_time{false};
    time_of_day time{};
    char status{'V'}; ///< 'A' valid, 'V' warning.
    bool has_date{false};
    uint8_t day{0};
    uint8_t month{0};
    uint8_t year2{0};  ///< Two-digit year; century resolution is the caller's policy.
    char mode{'\0'};   ///< FAA mode indicator (NMEA 2.3+), '\0' when absent or empty.
    char nav_status{'\0'}; ///< NMEA 4.1 navigational status, '\0' when absent or empty.
};

/// @brief ZDA: UTC time and date with a four-digit year.
struct zda_data
{
    bool has_time{false};
    time_of_day time{};
    bool has_date{false};
    uint8_t day{0};
    uint8_t month{0};
    uint16_t year{0};
    bool has_zone{false};
    int8_t zone_hours{0};
    uint8_t zone_minutes{0};
};

/// @brief GGA: fix data. Only time, quality and satellite count are retained.
struct gga_data
{
    bool has_time{false};
    time_of_day time{};
    uint8_t quality{0}; ///< 0 no fix, 1 GPS, 2 DGPS, 3 PPS, 4 RTK, 5 float RTK, 6 DR, 7 manual, 8 sim.
    bool has_satellites{false};
    uint8_t satellites{0};
};

/// @brief GSA: DOP and active satellites. Only selection and fix mode are retained.
struct gsa_data
{
    char selection{'\0'}; ///< 'A' automatic, 'M' manual, '\0' empty.
    uint8_t fix_mode{1};  ///< 1 no fix, 2 2D, 3 3D.
    bool has_system_id{false};
    uint8_t system_id{0};
};

/// @brief A parsed supported sentence. Only the member matching @ref type is meaningful.
struct sentence
{
    talker source{talker::gp};
    sentence_type type{sentence_type::rmc};
    rmc_data rmc{};
    zda_data zda{};
    gga_data gga{};
    gsa_data gsa{};
};

/// @brief Parse one sentence text "$...*hh" (no CR LF), as produced by @ref framer.
///
/// Total: every input either yields a sentence or an error; never reads outside @p text.
/// @return errc::malformed for structural or field-syntax errors (including length over
///         @ref k_max_text), errc::rejected for a checksum mismatch, errc::not_supported for a
///         well-formed sentence with an unsupported talker or type.
[[nodiscard]] result<sentence> parse(std::span<const char> text) noexcept;

/// @brief Byte-at-a-time sentence framer with a fixed 82-byte buffer.
///
/// Context: single producer (UART receive path or its deferred handler); not reentrant.
/// Each byte carries the local monotonic instant at which it was received; the instant of the
/// '$' byte is kept as the sentence's receipt time.
class framer
{
public:
    enum class event : uint8_t
    {
        none,           ///< Byte consumed, nothing completed.
        sentence,       ///< sentence() holds a complete frame (not yet checksum-validated).
        overflow,       ///< Frame exceeded 82 bytes; discarded until the next '$'.
        aborted,        ///< '$' arrived inside a frame; previous frame discarded, new one begun.
        bad_byte,       ///< Non-printable byte inside a frame; frame discarded.
        bad_terminator, ///< CR not followed by LF; frame discarded.
    };

    struct counters
    {
        uint32_t sentences{0};
        uint32_t overflows{0};
        uint32_t aborted{0};
        uint32_t bad_bytes{0};
        uint32_t bad_terminators{0};
        uint32_t noise_bytes{0}; ///< Bytes outside any frame.
    };

    [[nodiscard]] event push(char c, monotonic_time received) noexcept;

    /// @brief Last completed frame "$...*hh" without CR LF; valid until the next push().
    [[nodiscard]] std::span<const char> sentence_text() const noexcept
    {
        return std::span<const char>{m_buffer.data(), m_complete_length};
    }

    /// @brief Receipt instant of the '$' that started the last completed frame.
    [[nodiscard]] monotonic_time sentence_received() const noexcept
    {
        return m_complete_start;
    }

    [[nodiscard]] const counters& stats() const noexcept
    {
        return m_counters;
    }

    void reset() noexcept;

private:
    enum class state : uint8_t
    {
        idle,
        body,
        cr_seen,
    };

    void begin(monotonic_time received) noexcept;
    [[nodiscard]] event complete() noexcept;

    std::array<char, k_max_text> m_buffer{};
    std::size_t m_length{0};
    std::size_t m_complete_length{0};
    monotonic_time m_start{};
    monotonic_time m_complete_start{};
    state m_state{state::idle};
    counters m_counters{};
};

} // namespace chronos::gnss::nmea
