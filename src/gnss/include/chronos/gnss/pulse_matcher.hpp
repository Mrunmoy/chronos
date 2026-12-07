// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file pulse_matcher.hpp
/// @brief Bounded association of PPS edges with the absolute second each one marks.
///
/// A pulse only says "a second (or period) starts now"; a time message says which one.
/// Receivers differ in whether the message for an epoch is sent after that epoch's pulse
/// (gpsd's assumption for NMEA: gpsd/ppsthread.c labels a pulse with "last fix time + 1",
/// i.e. the message received after a pulse describes that pulse) or before it ("time of next
/// pulse" messages). The relation and the admissible receipt window are configuration, never
/// guessed. Behaviour derived from gpsd ppsthread.c (commit 9d47b43822a3: ambiguity comment on
/// late Skytraq messages, "second already handled", 1.1 s delay bound) and chrony refclock.c
/// (commit 372462ca6c1a: PPS pulses paired with a locked reference sample within maxlockage
/// pulses, rejected when off by more than 0.4 period); no code was copied.
///
/// Failure modes handled explicitly:
/// - message outside [min_delay, max_delay] of any pulse: unpaired (counted late/unpaired);
/// - two candidate pulses or conflicting messages for one pulse: ambiguous, no label;
/// - missing message: pulse unlabelled, unless the association is confirmed and the bounded
///   flywheel allows labelling from pulse numbering;
/// - missing pulse: message unpaired;
/// - wrong-second (off-by-one) association: every pairing implies base = label - index *
///   period; a pairing that disagrees with the confirmed base is rejected, and only
///   confirm_count consecutive agreeing pairings re-establish a new base. An optional
///   independent clock (core::clock_reader) cross-check rejects labels more than half a
///   period from local realtime when that clock claims to be synchronised well enough;
/// - receiver without fix / invalid status: pairing consumed, no label, confirmation reset;
/// - leap second: a 23:59:60 label is never emitted (not representable in POSIX time); a base
///   shift of exactly -1 s (insertion) or +1 s (deletion) across a UTC midnight is accepted
///   when a leap second was announced by the receiver or a 23:59:60 label was seen.
/// Limitation: a receiver whose messages are consistently mislabelled from the very first
/// pairing (e.g. relation configured wrongly) is only detectable with the clock cross-check.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"
#include "chronos/gnss/pps.hpp"
#include "chronos/gnss/time_message.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace chronos::gnss
{

/// @brief When the message labelling a pulse is received, relative to that pulse.
enum class label_relation : uint8_t
{
    message_follows_pulse,  ///< Received after the pulse it labels (typical NMEA RMC/ZDA).
    message_precedes_pulse, ///< Received before the pulse it labels ("next pulse" messages).
};

struct matcher_config
{
    label_relation relation{label_relation::message_follows_pulse};
    /// Admissible |receipt - pulse| window; (max_delay - min_delay) must be below period.
    nanoseconds min_delay{0};
    nanoseconds max_delay{900'000'000};
    /// Label step between consecutive pulse indices (the PPS period).
    nanoseconds period{1'000'000'000};
    /// Consecutive consistent pairings before labels are emitted.
    uint32_t confirm_count{3};
    /// Pulses that may be labelled from numbering alone while messages are missing (0 = off).
    uint32_t max_flywheel{0};
    /// Allowed reordering between capture/receipt timestamps and delivery to the matcher.
    nanoseconds delivery_grace{50'000'000};
    /// Pair messages whose validity is unknown (e.g. ZDA without correlated status).
    bool accept_unknown_validity{false};
};

enum class label_kind : uint8_t
{
    paired,     ///< Labelled by its own message, consistent with the confirmed base.
    flywheel,   ///< Labelled from numbering; message missing.
    unlabelled, ///< No usable label (see counters for why).
};

/// @brief Final outcome for one pulse.
struct labelled_pulse
{
    pps_pulse pulse{};
    label_kind kind{label_kind::unlabelled};
    realtime_time label{};
    leap_indicator leap{leap_indicator::unknown};
    bool gps_utc_valid{false};
    int16_t gps_minus_utc_s{0};
};

enum class association_state : uint8_t
{
    none,         ///< No pairing yet (or reset by a new pulse generation).
    confirming,   ///< Consistent pairings below confirm_count.
    confirmed,    ///< Labels are being emitted.
    inconsistent, ///< Last pairing disagreed with the confirmed base (wrong second).
    no_fix,       ///< Receiver reports invalid time.
};

struct matcher_statistics
{
    uint32_t pairs{0};
    uint32_t labelled{0};
    uint32_t flywheel{0};
    uint32_t unlabelled{0};
    uint32_t missing_messages{0};   ///< Pulses without a message in the window.
    uint32_t unpaired_messages{0};  ///< Messages without a pulse in the window.
    uint32_t late_messages{0};      ///< Unpaired, and later than max_delay after a pulse.
    uint32_t ambiguous{0};          ///< Two candidate pulses for one message.
    uint32_t conflicting_messages{0};
    uint32_t duplicate_messages{0};
    uint32_t wrong_second{0};       ///< Pairing inconsistent with the confirmed base.
    uint32_t rebased{0};
    uint32_t no_fix{0};
    uint32_t leap_labels_skipped{0};
    uint32_t leap_shifts{0};
    uint32_t cross_check_failures{0};
    uint32_t dropped{0};            ///< Bounded queues overflowed (oldest discarded).
};

/// @brief Event-driven pulse/message matcher with fixed-capacity queues.
///
/// Context: single execution context; not reentrant; never allocates. Outputs are queued
/// (capacity k_output_capacity) and drained with pop(); undrained outputs are overwritten
/// oldest-first and counted in statistics().dropped.
class pulse_matcher
{
public:
    static constexpr std::size_t k_pending_capacity = 4;
    static constexpr std::size_t k_output_capacity = 8;

    /// @param cross_check Optional independent local realtime; must outlive the matcher.
    explicit pulse_matcher(const matcher_config& config,
                           const core::clock_reader* cross_check = nullptr) noexcept;

    pulse_matcher(const pulse_matcher&) = delete;
    pulse_matcher& operator=(const pulse_matcher&) = delete;

    [[nodiscard]] static errc validate(const matcher_config& c) noexcept;
    [[nodiscard]] errc config_status() const noexcept
    {
        return m_config_status;
    }

    /// @brief An anchored/accepted pulse from the pps_engine.
    void on_pulse(const pps_pulse& p) noexcept;
    /// @brief A time message (NMEA-derived or binary).
    void on_message(const time_message& m) noexcept;
    /// @brief Finalise pulses and expire messages whose windows have closed at @p now.
    void service(monotonic_time now) noexcept;

    /// @brief Next finalised pulse, oldest first.
    [[nodiscard]] bool pop(labelled_pulse& out) noexcept;

    [[nodiscard]] association_state state() const noexcept
    {
        return m_state;
    }
    [[nodiscard]] const matcher_config& config() const noexcept
    {
        return m_config;
    }
    [[nodiscard]] const matcher_statistics& statistics() const noexcept
    {
        return m_stats;
    }

    void reset() noexcept;

private:
    struct pending_pulse
    {
        pps_pulse pulse{};
        bool paired{false};
        bool conflict{false};
        time_message message{};
    };

    [[nodiscard]] bool in_window(const pps_pulse& p, const time_message& m) const noexcept;
    void pair(pending_pulse& p, const time_message& m) noexcept;
    [[nodiscard]] bool try_pair(const time_message& m) noexcept;
    void finalise_due() noexcept;
    void finalise(const pending_pulse& p) noexcept;
    void expire_message(const time_message& m) noexcept;
    void emit(const labelled_pulse& out) noexcept;
    void advance(monotonic_time t) noexcept;
    [[nodiscard]] bool leap_shift_allowed(int64_t candidate_base, int64_t label_ns) const noexcept;
    [[nodiscard]] bool cross_check_ok(const pps_pulse& p, int64_t label_ns) noexcept;
    void remove_pulse(std::size_t i) noexcept;
    void remove_message(std::size_t i) noexcept;

    matcher_config m_config;
    const core::clock_reader* m_cross_check;
    errc m_config_status{errc::ok};

    std::array<pending_pulse, k_pending_capacity> m_pulses{};
    std::size_t m_pulse_count{0};
    std::array<time_message, k_pending_capacity> m_messages{};
    std::size_t m_message_count{0};
    std::array<labelled_pulse, k_output_capacity> m_out{};
    std::size_t m_out_head{0};
    std::size_t m_out_count{0};

    monotonic_time m_now{};
    bool m_have_now{false};
    bool m_have_last_pulse{false};
    monotonic_time m_last_pulse_time{};
    bool m_have_prev_pulse{false};
    monotonic_time m_prev_pulse_time{};
    uint32_t m_generation{0};

    bool m_has_base{false};
    int64_t m_base_ns{0};
    uint32_t m_confirmed{0};
    int64_t m_alt_base_ns{0};
    uint32_t m_alt_count{0};
    uint32_t m_flywheel_used{0};
    int64_t m_last_label_ns{0};
    bool m_has_last_label{false};
    bool m_leap_label_seen{false};
    bool m_has_announcement{false};
    leap_indicator m_announcement{leap_indicator::unknown};
    int64_t m_announcement_day{0};
    leap_indicator m_leap{leap_indicator::unknown};
    bool m_gps_utc_valid{false};
    int16_t m_gps_minus_utc_s{0};
    association_state m_state{association_state::none};
    matcher_statistics m_stats{};
};

} // namespace chronos::gnss
