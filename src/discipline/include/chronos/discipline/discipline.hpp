// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file discipline.hpp
/// @brief Reference management, selection, clock discipline, holdover and quality publication.
///
/// The engine is the only component that steers a clock. It receives observations from any
/// number of reference producers (NTP, PTP, GNSS/PPS, RTC, manual, ...) as an
/// sync::observation_sink and:
///
/// 1. validates each observation (structure, age, replay, trust policy, reference
///    synchronisation) and gates it with a per-reference median/MAD outlier filter;
/// 2. keeps a bounded table of references with freshness and reachability, runs an interval
///    intersection across the fresh references to reject falsetickers and selects one by
///    (trust, error bound), replacing the selection only for a clearly better or a failed one;
/// 3. feeds the selected reference's samples to a @ref servo and applies the result through
///    a @ref slewer (rate-limited phase correction) or, by explicit policy, a realtime step;
/// 4. tracks holdover on reference loss and publishes an honest clock_quality.
///
/// Correction frame: every measured offset theta is stored as theta + K(t), where K(t) is the
/// total correction the engine has applied to realtime up to the measurement instant (steps
/// plus slewed phase). Values in that frame are unaffected by the engine's own corrections,
/// so outlier windows and cross-reference comparisons stay valid across slews and steps.
///
/// State machine (mission §9 vocabulary):
/// * uninitialised: realtime was never established (clock quality uninitialised at init()).
/// * unsynchronised: realtime set (RTC, earlier sync) but no usable reference, or holdover
///   expired.
/// * acquiring: a reference is selected; frequency acquisition in progress, or tracking but
///   the error bound has not yet been within target.
/// * synchronised: tracking and max_error <= target_max_error.
/// * degraded: was synchronised with the current lock, max_error now above target.
/// * holdover: the selected reference was lost while tracking; free-running on the last
///   frequency estimate until max_error or the duration exceed their bounds.
/// * faulted: a sample beyond the panic threshold, or references that disagree with no
///   majority and no trust tier to break the tie. Clears on the next good selection/sample.
///
/// Error bounds published in clock_quality (since the last servo update at age a):
/// * max_error = |pending phase| + sample total_error + R * a + aging * a^2 / 2, with
///   R = dispersion_rate while tracking and the clock's max_frequency before the frequency is
///   known (acquiring/never tracked);
/// * est_error = |pending phase| + jitter + root_error + frequency_uncertainty * a
///   + aging * a^2 / 2, never more than max_error.
/// Path asymmetry is invisible to any one-way-agnostic method; it is covered only by what the
/// producer puts in the observation's uncertainty (e.g. NTP delay / 2).
///
/// Trust is never upgraded: the published trust is min(observation trust, the reference's
/// configured limit) of the selected reference, and untrusted while there is no lock.
///
/// Execution: not internally synchronised. on_observation(), on_reference_status(),
/// service() and every other mutator must be called from one context (or externally
/// serialised). service() must run at least every service_interval and at the instant it
/// returns. Clock readers are unaffected (the clock publishes its own state).

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"
#include "chronos/discipline/clock_control.hpp"
#include "chronos/discipline/outlier_filter.hpp"
#include "chronos/discipline/servo.hpp"
#include "chronos/discipline/slewer.hpp"
#include "chronos/discipline/temperature.hpp"
#include "chronos/sync/observation.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace chronos::discipline
{

/// @brief Largest reference table the engine accepts (bounds selection scratch space).
inline constexpr std::size_t k_max_references = 16U;

/// @brief When realtime may be stepped (rather than slewed) for |offset| > step_threshold.
enum class step_mode : uint8_t
{
    never,        ///< Always slew (offsets beyond the panic threshold are still refused).
    initial_only, ///< Step until the servo first tracks (chrony "makestep" for start-up).
    always,       ///< Step whenever a large offset persists for stepout (ntpd default).
};

struct discipline_config
{
    // ── loop ────────────────────────────────────────────────────
    uint32_t time_constant_s{32};   ///< Servo/slew time constant (1..65535 s).
    uint8_t acquisition_samples{4}; ///< Samples in the first frequency fit (2..16).
    nanoseconds acquisition_min_span{std::chrono::seconds{16}};
    frequency_offset max_slew{frequency_offset::from_ppb(500'000)}; ///< adjtime-like limit.
    nanoseconds service_interval{std::chrono::seconds{1}};

    // ── steps ───────────────────────────────────────────────────
    step_mode steps{step_mode::initial_only};
    nanoseconds step_threshold{std::chrono::milliseconds{128}}; ///< RFC 5905 STEPT.
    nanoseconds panic_threshold{std::chrono::seconds{1000}};    ///< RFC 5905 PANICT.
    nanoseconds stepout{std::chrono::seconds{900}};             ///< RFC 5905 WATCH.
    bool allow_backward_step{true};
    /// Apply the panic threshold to the very first setting of realtime too (ntpd without -g).
    bool panic_on_first_set{false};

    // ── references ──────────────────────────────────────────────
    trust_level min_trust{trust_level::unauthenticated};
    nanoseconds reference_timeout{std::chrono::seconds{1024}}; ///< Freshness of a reference.
    nanoseconds max_sample_age{std::chrono::seconds{1024}};    ///< Older observations refused.
    nanoseconds max_sample_error{std::chrono::seconds{16}};    ///< Larger total_error refused.
    uint32_t outlier_mad_multiplier{8}; ///< Gate = 8 MAD (~5.4 sigma; ~1.3 % false rejects).
    nanoseconds outlier_floor{0};       ///< Added to 2 * sample uncertainty for the outlier gate.

    // ── error bounds and holdover ───────────────────────────────
    frequency_offset dispersion_rate{frequency_offset::from_ppb(15'000)}; ///< RFC 5905 PHI.
    frequency_offset frequency_uncertainty_floor{frequency_offset::from_ppb(10)};
    frequency_offset aging_per_hour{}; ///< Bound on |d frequency / dt|, per hour.
    nanoseconds target_max_error{std::chrono::milliseconds{100}};
    nanoseconds holdover_max_error{std::chrono::seconds{1}};
    nanoseconds holdover_max_duration{std::chrono::hours{24}};
};

/// @brief Why an entry cannot currently be selected.
enum class reference_health : uint8_t
{
    usable,
    no_sample,
    stale,
    unreachable,
    untrusted,
    unsynchronised,
    falseticker,
};

/// @brief One row of the reference table (caller-owned storage; read-only to users).
struct reference_entry
{
    bool in_use{false};
    bool pinned{false}; ///< Registered explicitly; never evicted.
    sync::reference_id id{0};
    sync::reference_kind kind{sync::reference_kind::custom};
    sync::reference_status status{sync::reference_status::inactive};
    trust_level trust_limit{trust_level::local_authority};
    reference_health health{reference_health::no_sample};

    bool has_sample{false};
    trust_level trust{trust_level::untrusted}; ///< Effective trust of the last sample.
    nanoseconds last_local{0};                 ///< Monotonic instant of the last sample.
    nanoseconds last_seen{0};                  ///< When the last observation arrived.
    nanoseconds last_offset{0};                ///< Offset as measured.
    int64_t last_frame_value{0};               ///< Offset in the correction frame.
    nanoseconds last_error{0};                 ///< total_error() of the last sample.
    nanoseconds last_root_error{0};
    leap_indicator leap{leap_indicator::unknown};
    bool tai_offset_valid{false};
    int16_t tai_offset_s{0};
    uint8_t stratum{16};
    uint32_t accepted{0};
    uint32_t rejected{0};
    outlier_filter filter{};
};

/// @brief Plain calibration record for persistence (layout owned by the persistence layer).
struct calibration_record
{
    frequency_offset frequency{};             ///< Total oscillator correction at temperature.
    frequency_offset frequency_uncertainty{}; ///< 1-sigma-like uncertainty of @ref frequency.
    int32_t temperature_mdegc{0};
    bool temperature_valid{false};
    realtime_time timestamp{}; ///< Realtime when exported (meaningful if synchronised).
};

struct discipline_status
{
    sync_state state{sync_state::uninitialised};
    bool has_selection{false};
    sync::reference_id selected{0};
    servo_mode servo{servo_mode::acquiring};
    nanoseconds last_offset{0};   ///< Last offset fed to the servo.
    frequency_offset frequency{}; ///< Base frequency (servo + temperature).
    frequency_offset temperature_correction{};
    frequency_offset slew{};      ///< Current slew component.
    nanoseconds pending_phase{0}; ///< Phase still being slewed.
    nanoseconds jitter{0};
    frequency_offset frequency_uncertainty{};
    nanoseconds max_error{nanoseconds::max()};
    nanoseconds est_error{nanoseconds::max()};
    nanoseconds since_update{nanoseconds::max()};
    /// First sample -> first synchronised, or -1 ns if not yet synchronised.
    nanoseconds convergence_time{-1};
};

struct discipline_stats
{
    uint32_t observations{0};
    uint32_t accepted{0};
    uint32_t rejected_malformed{0};
    uint32_t rejected_stale{0};
    uint32_t rejected_untrusted{0};
    uint32_t rejected_unsynchronised{0};
    uint32_t rejected_error_bound{0};
    uint32_t rejected_outlier{0};
    uint32_t rejected_panic{0};
    uint32_t table_full{0};
    uint32_t servo_updates{0};
    uint32_t spikes{0};
    uint32_t steps{0};
    uint32_t steps_refused{0};
    uint32_t selection_changes{0};
    uint32_t falsetickers{0};
    uint32_t inconsistent{0};
    uint32_t holdover_entries{0};
    uint32_t holdover_expiries{0};
    uint32_t frequency_errors{0};
    uint32_t temperature_errors{0};
};

/// @brief Discipline engine over caller-owned reference storage. See file documentation.
class discipline_engine final : public sync::observation_sink
{
public:
    // ── construction ────────────────────────────────────────────

    /// @param clock Clock to steer; must outlive the engine.
    /// @param srv Servo; must outlive the engine.
    /// @param table Reference storage (1..k_max_references entries); must outlive the engine.
    discipline_engine(clock_control& clock, servo& srv, std::span<reference_entry> table,
                      const discipline_config& cfg) noexcept;

    discipline_engine(const discipline_engine&) = delete;
    discipline_engine& operator=(const discipline_engine&) = delete;

    /// @brief Validate configuration and adopt the clock's current state.
    /// @return errc::invalid_argument for an unusable configuration or table.
    [[nodiscard]] errc init() noexcept;

    // ── observation_sink ────────────────────────────────────────

    void on_observation(const sync::time_observation& obs) noexcept override;
    void on_reference_status(sync::reference_id source,
                             sync::reference_status status) noexcept override;

    // ── periodic ────────────────────────────────────────────────

    /// @brief Advance slewing, temperature compensation, freshness and holdover; publish
    ///        quality. @return Monotonic instant by which service() must run again.
    [[nodiscard]] monotonic_time service() noexcept;

    // ── references ──────────────────────────────────────────────

    /// @brief Pre-register a reference (never evicted) with a trust ceiling.
    /// @return errc::no_resources when the table is full.
    [[nodiscard]] errc register_reference(sync::reference_id id, sync::reference_kind kind,
                                          trust_level trust_limit) noexcept;
    /// @return errc::not_found for an unknown id.
    [[nodiscard]] errc remove_reference(sync::reference_id id) noexcept;
    [[nodiscard]] std::span<const reference_entry> references() const noexcept
    {
        return m_table;
    }

    // ── manual adjustment ───────────────────────────────────────

    /// @brief adjtime()-like: slew realtime by @p delta at max_slew.
    /// @return errc::busy while a reference is selected, errc::invalid_state before realtime
    ///         is established.
    [[nodiscard]] errc slew_realtime(nanoseconds delta) noexcept;

    // ── calibration and temperature ─────────────────────────────

    /// @return errc::unsynchronised until the servo has tracked a reference.
    [[nodiscard]] result<calibration_record> export_calibration() const noexcept;
    /// @brief Seed the frequency (skips acquisition, NTP "FSET").
    /// @return errc::invalid_state while a reference is selected, errc::out_of_range for a
    ///         frequency beyond the clock's limit or a negative uncertainty.
    [[nodiscard]] errc import_calibration(const calibration_record& rec) noexcept;
    /// @brief Install (or with nullptr remove) temperature compensation.
    void set_temperature_compensation(temperature_sensor* sensor,
                                      const temperature_model& model) noexcept;

    // ── observability ───────────────────────────────────────────

    [[nodiscard]] discipline_status status() const noexcept;
    [[nodiscard]] const discipline_stats& stats() const noexcept
    {
        return m_stats;
    }
    [[nodiscard]] const discipline_config& config() const noexcept
    {
        return m_cfg;
    }

private:
    static constexpr std::size_t k_none = SIZE_MAX;

    struct bounds
    {
        nanoseconds max_error;
        nanoseconds est_error;
    };

    [[nodiscard]] int64_t now_ns() const noexcept;
    [[nodiscard]] int64_t frame_at(int64_t t) const noexcept;
    [[nodiscard]] std::size_t find(sync::reference_id id) const noexcept;
    [[nodiscard]] std::size_t find_or_allocate(sync::reference_id id) noexcept;
    [[nodiscard]] bool usable_status(sync::reference_status s) const noexcept;
    void assess(reference_entry& e, int64_t now) const noexcept;
    void reselect(int64_t now) noexcept;
    void on_selection_lost(int64_t now) noexcept;
    void process(const sync::time_observation& obs, int64_t offset, int64_t now) noexcept;
    [[nodiscard]] bool may_step(int64_t delta) const noexcept;
    [[nodiscard]] bool step(int64_t delta, int64_t now) noexcept;
    void record_update(const sync::time_observation& obs, int64_t offset) noexcept;
    void apply_base(int64_t now) noexcept;
    void apply_frequency() noexcept;
    [[nodiscard]] bounds error_bounds(int64_t now) const noexcept;
    [[nodiscard]] sync_state derive_state(const bounds& b) const noexcept;
    void publish(int64_t now) noexcept;

    clock_control& m_clock;
    servo& m_servo;
    std::span<reference_entry> m_table;
    discipline_config m_cfg;
    slewer m_slewer;
    temperature_sensor* m_sensor{nullptr};
    temperature_model m_model{};
    discipline_stats m_stats{};

    sync_state m_state{sync_state::uninitialised};
    std::size_t m_selected{k_none};
    int64_t m_steps_total{0};
    int64_t m_applied_frequency{0};
    int64_t m_temp_correction{0};
    int32_t m_temperature{0};
    bool m_temperature_valid{false};
    int64_t m_clock_max{0};

    bool m_realtime_set{false};
    bool m_ever_tracked{false};
    bool m_have_update{false};
    bool m_was_synchronised{false};
    bool m_panic{false};
    bool m_inconsistent{false};
    bool m_holdover{false};
    int64_t m_holdover_start{0};
    bool m_spike{false};
    int64_t m_spike_start{0};

    // Last servo update.
    int64_t m_update_local{0};
    int64_t m_last_offset{0};
    int64_t m_sample_error{0};
    int64_t m_root_error{0};
    trust_level m_trust{trust_level::untrusted};
    leap_indicator m_leap{leap_indicator::unknown};
    uint8_t m_stratum{16}; ///< Last selected sample's stratum (kept across holdover).
    int64_t m_jitter{0};
    int64_t m_freq_uncertainty{0};
    int64_t m_last_frequency{0};
    bool m_acq_started{false};
    int64_t m_acq_first_local{0};
    int16_t m_tai_offset{-1};

    bool m_have_first_sample{false};
    int64_t m_first_sample{0};
    int64_t m_convergence{-1};
};

namespace detail
{
template <std::size_t Capacity>
struct discipline_storage
{
    std::array<reference_entry, Capacity> table{};
    pi_servo fixed_servo;

    discipline_storage(const clock_control& clock, const discipline_config& cfg) noexcept
        : fixed_servo(servo_config{cfg.time_constant_s, clock.max_frequency(),
                                   cfg.acquisition_samples, cfg.acquisition_min_span})
    {
    }
};
} // namespace detail

/// @brief Engine with built-in storage for @p Capacity references and the fixed-point servo.
///
/// Attach engine() to producers as their observation_sink.
template <std::size_t Capacity>
class clock_discipline : private detail::discipline_storage<Capacity>
{
public:
    static_assert(Capacity >= 1U && Capacity <= k_max_references, "unsupported capacity");

    explicit clock_discipline(clock_control& clock, const discipline_config& cfg = {}) noexcept
        : detail::discipline_storage<Capacity>(clock, cfg)
        , m_engine(clock, this->fixed_servo, this->table, cfg)
    {
    }

    clock_discipline(const clock_discipline&) = delete;
    clock_discipline& operator=(const clock_discipline&) = delete;

    [[nodiscard]] discipline_engine& engine() noexcept
    {
        return m_engine;
    }
    [[nodiscard]] const discipline_engine& engine() const noexcept
    {
        return m_engine;
    }

private:
    discipline_engine m_engine;
};

} // namespace chronos::discipline
