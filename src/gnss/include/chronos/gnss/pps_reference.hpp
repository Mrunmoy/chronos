// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file pps_reference.hpp
/// @brief Reference producers that turn pulses (+ time messages) into sync::time_observations.
///
/// - @ref pps_time_reference: GNSS receiver PPS output plus its time messages. Labelled pulses
///   are reported as reference_kind::pps; optionally, while no pulse train is present, valid
///   messages alone are reported as reference_kind::gnss with a large configured uncertainty.
/// - @ref external_pulse_reference: a pulse every N seconds from a known master (no time
///   messages); labels come from a caller assertion or from an adequately synchronised local
///   clock. Reported as reference_kind::external_pulse.
///
/// Producers only report; they never discipline a clock. Trust defaults to unauthenticated
/// (GNSS signals and external wiring are not authenticated); trust_level::local_authority is
/// used only when configured.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"
#include "chronos/gnss/pps.hpp"
#include "chronos/gnss/pulse_matcher.hpp"
#include "chronos/gnss/time_message.hpp"
#include "chronos/sync/observation.hpp"

#include <cstdint>
#include <span>

namespace chronos::gnss
{

/// @brief Error budget shared by pulse-based references.
struct pulse_error_budget
{
    /// Accuracy claimed for the pulse source itself (receiver datasheet, master spec).
    nanoseconds source_uncertainty{100};
    /// Capture timestamp resolution / quantisation half-width.
    nanoseconds capture_resolution{1'000};
    /// Reported as observation.root_error.
    nanoseconds root_error{0};
};

struct pps_reference_config
{
    sync::reference_id id{0};
    trust_level trust{trust_level::unauthenticated};
    pulse_error_budget budget{};
    /// Report valid messages as reference_kind::gnss while the PPS engine is idle or lost.
    bool emit_message_only{false};
    /// Typical delay from the labelled epoch to the message's receipt time (subtracted).
    nanoseconds message_latency{0};
    /// Uncertainty of message-only observations (serial timing is poor: hundreds of ms).
    nanoseconds message_uncertainty{1'000'000'000};
    /// No pulse and no message for this long: unreachable.
    nanoseconds silence_timeout{3'000'000'000};
};

/// @brief GNSS PPS + time-message reference producer.
///
/// Context: one execution context for all entry points; not reentrant; never allocates.
/// Calls into @p sink happen synchronously from on_edge()/on_message()/service().
class pps_time_reference
{
public:
    /// @param window Caller-owned PPS statistics window (>= 2 entries).
    /// @param cross_check Optional independent clock for wrong-second detection.
    pps_time_reference(const pps_reference_config& config, const pps_config& pps,
                       const matcher_config& matcher, std::span<pps_window_entry> window,
                       sync::observation_sink& sink,
                       const core::clock_reader* cross_check = nullptr) noexcept;

    pps_time_reference(const pps_time_reference&) = delete;
    pps_time_reference& operator=(const pps_time_reference&) = delete;

    /// @return errc::invalid_argument if any configuration is invalid (nothing is reported).
    [[nodiscard]] errc config_status() const noexcept;

    /// @brief A captured edge (from the capture interrupt's deferred handler).
    pulse_verdict on_edge(const pps_capture& capture) noexcept;
    /// @brief A time message (from nmea_time_source or a binary decoder).
    void on_message(const time_message& message) noexcept;
    /// @brief Periodic housekeeping: holdover/loss, window expiry, silence detection.
    void service(monotonic_time now) noexcept;

    [[nodiscard]] const pps_engine& engine() const noexcept
    {
        return m_engine;
    }
    [[nodiscard]] const pulse_matcher& matcher() const noexcept
    {
        return m_matcher;
    }
    [[nodiscard]] sync::reference_status status() const noexcept
    {
        return m_status;
    }
    [[nodiscard]] uint32_t observations() const noexcept
    {
        return m_observations;
    }

private:
    void drain() noexcept;
    void report(const labelled_pulse& p) noexcept;
    void update_status() noexcept;
    void set_status(sync::reference_status s) noexcept;

    pps_reference_config m_config;
    pps_engine m_engine;
    pulse_matcher m_matcher;
    sync::observation_sink& m_sink;
    sync::reference_status m_status{sync::reference_status::inactive};
    monotonic_time m_now{};
    monotonic_time m_last_activity{};
    monotonic_time m_last_observation{};
    bool m_active{false};
    bool m_observed{false};
    fix_validity m_last_validity{fix_validity::unknown};
    uint32_t m_observations{0};
};

struct external_pulse_config
{
    sync::reference_id id{0};
    trust_level trust{trust_level::unauthenticated};
    pulse_error_budget budget{};
    /// Pulses occur at realtime instants t with t mod period == phase.
    nanoseconds phase{0};
    /// Largest local-clock max_error accepted for labelling from the clock (clamped to 0.4
    /// period). 0 disables clock labelling: only anchor() labels.
    nanoseconds max_clock_error{0};
};

/// @brief Pulse-every-N reference from a known master, reusing the PPS engine.
///
/// Labels: after anchor(generation, index, label) for the current pulse generation, pulse i
/// is labelled label + (i - index) * period. Without an anchor, a pulse is labelled with the
/// grid point (phase + k * period) nearest to the local realtime estimate, only if the
/// supplied clock reports sync_state::synchronised with max_error within the configured bound
/// (mirrors chrony's unlocked PPS refclock, which completes pulses from the system clock only
/// when synchronised within half a period). A re-anchored pulse train invalidates the anchor.
class external_pulse_reference
{
public:
    external_pulse_reference(const external_pulse_config& config, const pps_config& pps,
                             std::span<pps_window_entry> window, sync::observation_sink& sink,
                             const core::clock_reader* clock = nullptr) noexcept;

    external_pulse_reference(const external_pulse_reference&) = delete;
    external_pulse_reference& operator=(const external_pulse_reference&) = delete;

    [[nodiscard]] errc config_status() const noexcept;

    /// @brief Assert that pulse @p index of @p generation marks realtime @p label.
    /// @return errc::stale when @p generation is not the engine's current generation.
    [[nodiscard]] errc anchor(uint32_t generation, uint64_t index, realtime_time label) noexcept;

    pulse_verdict on_edge(const pps_capture& capture) noexcept;
    void service(monotonic_time now) noexcept;

    [[nodiscard]] const pps_engine& engine() const noexcept
    {
        return m_engine;
    }
    [[nodiscard]] sync::reference_status status() const noexcept
    {
        return m_status;
    }
    [[nodiscard]] uint32_t observations() const noexcept
    {
        return m_observations;
    }

private:
    [[nodiscard]] result<realtime_time> label_for(const pps_pulse& p) const noexcept;
    void set_status(sync::reference_status s) noexcept;

    external_pulse_config m_config;
    pps_engine m_engine;
    sync::observation_sink& m_sink;
    const core::clock_reader* m_clock;
    bool m_anchored{false};
    uint32_t m_anchor_generation{0};
    uint64_t m_anchor_index{0};
    realtime_time m_anchor_label{};
    sync::reference_status m_status{sync::reference_status::inactive};
    uint32_t m_observations{0};
};

} // namespace chronos::gnss
