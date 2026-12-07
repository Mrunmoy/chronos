// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file pps.hpp
/// @brief Portable pulse-per-second (or pulse-every-N) edge processing.
///
/// Hardware capture stays outside: the integrator delivers each captured edge as a local
/// monotonic instant (directly, or as counter ticks converted with @ref capture_time). The
/// engine validates the pulse train, numbers pulses, detects missing, duplicate, spurious and
/// trailing edges, estimates the local clock's rate against the pulses (fixed point), keeps
/// bounded jitter statistics and tracks a lock / holdover state. It does not know which
/// absolute second a pulse marks (see pulse_matcher.hpp) and never disciplines a clock.
///
/// Behavioural sources (no PPS standard is normative here):
/// - RFC 2783 (PPS API, spec-cache copy sha256 852889683c6a...): assert/clear edges,
///   per-edge sequence numbers, offset (delay) compensation applied to captured timestamps.
/// - Linux Documentation/driver-api/pps.rst (fetched 2026-12-07, sha256 3d15c5a993ea...):
///   assert/clear naming, echo of the inactive edge.
/// - gpsd gpsd/ppsthread.c (commit 9d47b43822a3): cycle classification with a tolerance
///   window, duplicate-second suppression, "invisible pulse" handling.
/// - chrony refclock documentation (chrony.conf(5) 4.6) and refclock.c (commit 372462ca6c1a,
///   behaviour only, no code used): pulse "width" used to reject the wrong edge when hardware
///   reports both edges indistinguishably.
///
/// Conservative decisions: an edge whose interval is not within tolerance of a whole number
/// of periods is rejected, never re-phased, until @ref pps_config::reanchor_after mutually
/// consistent rejected edges prove the train moved (then a new generation starts and pulse
/// numbering restarts); gaps that cannot be bridged unambiguously also start a new generation.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::gnss
{

/// @brief Transition captured by the hardware.
enum class signal_edge : uint8_t
{
    rising,
    falling,
    unspecified, ///< Hardware does not report the transition direction.
};

/// @brief Which level is the pulse; its leading edge marks the epoch.
enum class pulse_polarity : uint8_t
{
    active_high, ///< On-time edge is rising (RFC 2783 "assert" on most hardware).
    active_low,  ///< On-time edge is falling.
};

/// @brief One captured edge.
struct pps_capture
{
    monotonic_time time{};
    signal_edge edge{signal_edge::unspecified};
    bool has_sequence{false};
    uint32_t sequence{0}; ///< Hardware/driver event sequence number for this edge kind.
};

/// @brief Relationship between a free-running capture counter and the monotonic clock,
///        sampled by the integrator (e.g. counter and clock read back-to-back).
struct tick_correlation
{
    uint64_t ref_ticks{0};
    monotonic_time ref_time{};
    uint64_t hz{0};
    uint64_t mask{UINT64_MAX}; ///< Counter width mask.
};

/// @brief Convert a captured counter value to the monotonic domain.
///
/// The capture must lie within half the counter's wrap period of @p c.ref_ticks (before or
/// after); rounding is to the nearest nanosecond.
/// @return errc::invalid_argument for hz == 0, errc::overflow when out of range.
[[nodiscard]] result<monotonic_time> capture_time(const tick_correlation& c,
                                                  uint64_t captured_ticks) noexcept;

struct pps_config
{
    nanoseconds period{1'000'000'000};  ///< Nominal pulse period (> 0).
    nanoseconds tolerance{1'000'000};   ///< Allowed |interval - n * period| (< period / 4).
    pulse_polarity polarity{pulse_polarity::active_high};
    /// Nominal pulse width (0 = unknown). With unspecified-edge captures, an edge this long
    /// after an accepted pulse is classified as the trailing edge.
    nanoseconds pulse_width{0};
    nanoseconds width_tolerance{1'000'000};
    /// Total fixed delay from the true epoch to the captured edge: antenna cable, receiver
    /// output and capture latency. Subtracted from every captured instant.
    nanoseconds delay_compensation{0};
    /// Consecutive pulses (no gap) needed to declare lock.
    uint32_t lock_pulses{4};
    /// Missing pulses tolerated in a row while locked; more ends lock (re-acquire).
    uint32_t max_missing{2};
    /// Without pulses for longer than this, holdover ends and the state becomes lost.
    nanoseconds holdover_limit{60'000'000'000};
    /// Bound on local-vs-pulse rate error used to bridge gaps (ppm).
    uint32_t max_rate_error_ppm{100};
    /// Mutually consistent rejected edges in a row that re-anchor the train.
    uint32_t reanchor_after{3};
};

enum class pps_state : uint8_t
{
    idle,      ///< No pulse seen yet.
    acquiring, ///< Pulses arriving; not yet lock_pulses consecutive.
    locked,    ///< Train consistent.
    holdover,  ///< Was locked; pulses missing.
    lost,      ///< No pulses beyond holdover_limit; next pulse re-anchors.
};

enum class pulse_verdict : uint8_t
{
    anchored,          ///< First pulse of a new generation (numbering restarts at 0).
    accepted,          ///< Consistent with the train.
    duplicate,         ///< Same pulse delivered twice (same sequence or within tolerance).
    spurious,          ///< Not on the train; ignored.
    trailing_edge,     ///< Opposite edge of an accepted pulse; ignored.
    out_of_order,      ///< Earlier than the last accepted pulse.
};

/// @brief An anchored or accepted pulse.
struct pps_pulse
{
    monotonic_time on_time{};    ///< Captured instant minus delay compensation.
    uint64_t index{0};           ///< Periods since the generation's anchor pulse.
    uint32_t generation{0};      ///< Increments on every (re-)anchor.
    uint32_t missed{0};          ///< Pulses missing immediately before this one.
    nanoseconds interval_error{0}; ///< Interval minus predicted interval.
};

struct pps_result
{
    pulse_verdict verdict{pulse_verdict::spurious};
    pps_pulse pulse{}; ///< Meaningful for anchored / accepted.
};

/// @brief Caller-provided window storage element (one per remembered pulse).
struct pps_window_entry
{
    monotonic_time on_time{};
    uint64_t index{0};
    int64_t error_ns{0};
    bool has_error{false};
};

struct pps_statistics
{
    uint32_t accepted{0};
    uint32_t anchors{0};
    uint32_t missing{0};
    uint32_t duplicates{0};
    uint32_t spurious{0};
    uint32_t trailing_edges{0};
    uint32_t width_violations{0}; ///< Trailing edge at an unexpected width (polarity suspect).
    uint32_t out_of_order{0};
    uint32_t sequence_gaps{0};    ///< Sequence numbers show events lost before delivery.
    uint32_t jitter_samples{0};
    nanoseconds jitter_mean{0};
    nanoseconds jitter_rms{0};    ///< RMS of interval errors in the window.
    nanoseconds jitter_max{0};    ///< Max |interval error| in the window.
};

/// @brief Pulse train validator and rate estimator.
///
/// Context: one execution context (typically the deferred handler of the capture interrupt);
/// not reentrant, never allocates, O(window) worst case per call.
class pps_engine
{
public:
    /// @param window Storage for the last window.size() accepted pulses (>= 2); owned by the
    ///        caller and must outlive the engine.
    pps_engine(const pps_config& config, std::span<pps_window_entry> window) noexcept;

    pps_engine(const pps_engine&) = delete;
    pps_engine& operator=(const pps_engine&) = delete;

    /// @brief errc::invalid_argument when @p c (or window size) violates the documented ranges.
    [[nodiscard]] static errc validate(const pps_config& c, std::size_t window_size) noexcept;

    /// @brief Configuration check result of construction; when not ok every edge is rejected
    ///        as spurious.
    [[nodiscard]] errc config_status() const noexcept
    {
        return m_config_status;
    }

    [[nodiscard]] pps_result on_edge(const pps_capture& capture) noexcept;

    /// @brief Advance time-driven transitions (locked -> holdover -> lost) at local time @p now.
    pps_state service(monotonic_time now) noexcept;

    [[nodiscard]] pps_state state() const noexcept
    {
        return m_state;
    }

    /// @brief Rate of the local monotonic clock relative to the pulse source,
    ///        (local - reference) / reference, from the window's first and last pulses.
    /// @return errc::unavailable until two pulses of one generation are in the window.
    [[nodiscard]] result<frequency_offset> frequency() const noexcept;

    /// @brief Period predicted from the window (nominal until a rate estimate exists).
    [[nodiscard]] nanoseconds estimated_period() const noexcept;

    /// @brief Counters and jitter statistics over the current window.
    [[nodiscard]] pps_statistics statistics() const noexcept;

    /// @brief Last accepted pulse (meaningful once state() != idle).
    [[nodiscard]] const pps_pulse& last_pulse() const noexcept
    {
        return m_last;
    }

    [[nodiscard]] const pps_config& config() const noexcept
    {
        return m_config;
    }

    void reset() noexcept;

private:
    [[nodiscard]] pps_result anchor(monotonic_time t, const pps_capture& c) noexcept;
    void push_window(monotonic_time t, uint64_t index, int64_t error, bool has_error) noexcept;
    [[nodiscard]] const pps_window_entry& oldest() const noexcept;
    [[nodiscard]] const pps_window_entry& newest() const noexcept;
    [[nodiscard]] monotonic_time on_time_of(const pps_capture& c) const noexcept;
    [[nodiscard]] bool is_on_time_edge(signal_edge e) const noexcept;
    [[nodiscard]] nanoseconds gap_allowance(uint64_t periods) const noexcept;

    pps_config m_config;
    std::span<pps_window_entry> m_window;
    errc m_config_status{errc::ok};
    std::size_t m_head{0};
    std::size_t m_count{0};
    pps_state m_state{pps_state::idle};
    pps_pulse m_last{};
    uint32_t m_generation{0};
    uint32_t m_good_run{0};
    bool m_last_has_sequence{false};
    uint32_t m_last_sequence{0};
    uint32_t m_edges_since_accept{0};
    uint32_t m_alt_run{0};
    monotonic_time m_alt_last{};
    pps_statistics m_stats{};
};

} // namespace chronos::gnss
