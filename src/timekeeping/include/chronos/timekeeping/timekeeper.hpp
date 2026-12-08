// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file timekeeper.hpp
/// @brief System clock domains derived from one clocksource.
///
/// Model (after the Linux timekeeping core, independently implemented):
/// * The clocksource counter is accumulated into nanosecond bases at least once per
///   max_update_interval by calling update(). Between updates, readers compute
///   base + ((counter - cycle_last) * mult + frac) >> shift without locks (seqlock).
/// * raw_monotonic uses the nominal mult; monotonic uses the frequency-adjusted mult. Any mult
///   change first accumulates at the current counter value, so monotonic is continuous and
///   non-decreasing across adjustments.
/// * realtime = monotonic + offs_real (only offs_real steps), boottime = monotonic + offs_boot,
///   tai = realtime + tai_offset.
///
/// Concurrency: readers are lock-free and may run on any core or thread. All mutating calls are
/// serialised with the injected writer lock (init() included), so with a blocking lock (RTOS
/// mutex) all mutating calls must run in thread context. Readers that can preempt a writer on
/// the same core (ISRs) must use the try_* readers. See core::seqlock.

#pragma once

#include "chronos/clocksource/clocksource.hpp"
#include "chronos/core/clock_reader.hpp"
#include "chronos/core/error.hpp"
#include "chronos/core/lock.hpp"
#include "chronos/core/seqlock.hpp"
#include "chronos/core/status.hpp"
#include "chronos/core/time.hpp"

#include <atomic>
#include <cstdint>

namespace chronos::timekeeping
{

/// @brief Policy for realtime steps.
struct step_policy
{
    bool allow_backward{true};                ///< Permit realtime to move backwards on a step.
    nanoseconds max_step{nanoseconds::max()}; ///< Reject steps larger than this magnitude.
};

struct timekeeper_config
{
    /// update() is guaranteed by the integrator to run at least this often. Must be shorter
    /// than the clocksource's max_observation_interval().
    nanoseconds max_update_interval{std::chrono::seconds{1}};
    /// Bound on |frequency adjustment| accepted by set_frequency().
    uint32_t max_frequency_adjust_ppm{500};
    /// Initial realtime offset (e.g. from an RTC); quality starts unsynchronised if set.
    step_policy realtime_steps{};
};

/// @brief Counter deadline for programming a clockevent.
struct tick_deadline
{
    ticks value{};       ///< Masked counter value.
    bool clamped{false}; ///< Target was beyond max_update_interval; re-arm after expiry.
};

struct timekeeper_stats
{
    uint64_t updates{0};
    uint64_t frequency_changes{0};
    uint64_t realtime_steps{0};
    uint64_t rejected_steps{0};
    uint64_t max_update_delta_ticks{0}; ///< Largest observed counter delta between updates.
    uint64_t late_updates{0}; ///< Updates later than max_update_interval at the counter's fastest
                              ///< tolerated rate (nominal + frequency_tolerance_ppm).
};

class timekeeper final : public core::clock_reader
{
public:
    // ── construction ────────────────────────────────────────────

    /// @param source Counter; must outlive the timekeeper.
    /// @param writer_lock Serialises writers; must outlive the timekeeper.
    timekeeper(const clocksource::clocksource& source, core::lock_interface& writer_lock,
               const timekeeper_config& config = {}) noexcept;

    timekeeper(const timekeeper&) = delete;
    timekeeper& operator=(const timekeeper&) = delete;

    /// @brief Validate configuration, compute scale factors and start all clocks at zero.
    ///
    /// Takes the writer lock (like every mutating call), so it must run in a context where that
    /// lock may be acquired: with an RTOS mutex or other blocking lock, call it from thread
    /// (task) context, never from an ISR or before the scheduler allows blocking calls. With an
    /// interrupt-masking critical section it may run anywhere. Readers must not be used before
    /// init() has returned errc::ok.
    /// @return errc::invalid_argument for an unusable clocksource/config combination.
    [[nodiscard]] errc init() noexcept;

    // ── readers (lock-free) ─────────────────────────────────────

    [[nodiscard]] raw_monotonic_time raw_monotonic_now() const noexcept;
    [[nodiscard]] monotonic_time monotonic_now() const noexcept override;
    /// @brief Boottime; saturates at ±int64 max if mono+offs_boot would overflow.
    [[nodiscard]] boottime_time boottime_now() const noexcept;
    /// @brief Realtime; saturates at ±int64 max if mono+offs_real would overflow.
    [[nodiscard]] realtime_time realtime_now() const noexcept override;
    /// @return errc::unsynchronised when the TAI-UTC offset is unknown;
    ///         errc::overflow when mono+offs(+TAI) would overflow int64.
    [[nodiscard]] result<tai_time> tai_now() const noexcept;
    /// @brief Runtime-selected clock as nanoseconds since that clock's epoch.
    /// @return errc::overflow when composing mono with an offset would overflow int64.
    [[nodiscard]] result<nanoseconds> now(clock_id id) const noexcept;
    /// @brief Bounded-retry read for contexts that can preempt a writer (ISRs).
    /// @return errc::retry if a consistent snapshot was not obtained within @p attempts.
    [[nodiscard]] result<nanoseconds> try_now(clock_id id, uint32_t attempts) const noexcept;

    /// @brief Project monotonic @p t into realtime; saturates on int64 overflow.
    [[nodiscard]] realtime_time to_realtime(monotonic_time t) const noexcept override;
    [[nodiscard]] clock_quality quality() const noexcept override;
    [[nodiscard]] frequency_offset frequency() const noexcept;
    /// @brief Duration of one counter tick at the current nominal rate, rounded up.
    [[nodiscard]] nanoseconds resolution() const noexcept;
    /// @brief False once a resume happened whose suspended duration was unknown.
    [[nodiscard]] bool boottime_includes_suspend() const noexcept;
    /// @brief Incremented on every realtime step; lets realtime-deadline users re-evaluate.
    [[nodiscard]] uint32_t realtime_generation() const noexcept;

    /// @brief Counter value at which monotonic reaches @p t (rounded so it never fires early).
    ///
    /// Contract: deadlines at or before the published mono_ns return the current cycle without
    /// signed subtraction (safe for INT64_MIN..INT64_MAX). Future deadlines beyond the
    /// clocksource horizon set @c clamped. No signed overflow UB on representational extremes.
    [[nodiscard]] tick_deadline ticks_for(monotonic_time t) const noexcept;

    // ── writers (serialised) ────────────────────────────────────

    /// @brief Accumulate elapsed counter time. Call at least every max_update_interval.
    void update() noexcept;

    /// @brief Set the monotonic/realtime rate correction relative to nominal.
    /// @return errc::out_of_range beyond max_frequency_adjust_ppm.
    [[nodiscard]] errc set_frequency(frequency_offset offset) noexcept;

    /// @brief Step realtime by @p delta (monotonic unaffected).
    /// @return errc::rejected by step policy.
    [[nodiscard]] errc step_realtime(nanoseconds delta) noexcept;

    /// @brief Set realtime to @p t (monotonic unaffected), subject to step policy unless this
    ///        is the first time realtime is established.
    [[nodiscard]] errc set_realtime(realtime_time t) noexcept;

    /// @brief The counter's rate changed (DVFS, prescaler or clock-tree change) to @p new_hz.
    ///
    /// Elapsed ticks are accumulated at the old rate, the fractional nanosecond state is
    /// rescaled, and the new scale is published in the same write section, so every clock stays
    /// continuous and monotonic never decreases. Call it as close as possible to the moment the
    /// rate switches: ticks counted between the switch and this call are converted at the wrong
    /// rate, an error of (ticks in that window) x |1/old_hz - 1/new_hz|. The frequency
    /// correction (set_frequency) is kept and applied to the new nominal rate.
    /// @return errc::not_supported unless the clocksource sets frequency_may_change;
    ///         errc::invalid_argument if @p new_hz is 0 or makes max_update_interval reach the
    ///         counter's max_observation_interval (state unchanged).
    [[nodiscard]] errc set_source_frequency(uint64_t new_hz) noexcept;

    [[nodiscard]] errc set_tai_offset(int16_t tai_minus_utc_s) noexcept;
    void set_quality(const clock_quality& q) noexcept;
    void set_step_policy(const step_policy& p) noexcept;

    /// @brief Freeze monotonic ahead of a system suspend.
    [[nodiscard]] errc suspend() noexcept;
    /// @brief Resume after suspend. @p slept: measured suspend duration when known externally
    ///        (e.g. RTC); otherwise taken from a clocksource that continues in suspend.
    [[nodiscard]] errc resume(const nanoseconds* slept = nullptr) noexcept;

    [[nodiscard]] timekeeper_stats stats() const noexcept;
    [[nodiscard]] const timekeeper_config& config() const noexcept
    {
        return m_config;
    }

private:
    struct state
    {
        uint64_t cycle_last;
        uint64_t mask;
        uint64_t mult;
        uint64_t raw_mult;
        uint64_t max_delta;
        int64_t mono_ns;
        uint64_t mono_frac;
        int64_t raw_ns;
        uint64_t raw_frac;
        int64_t offs_real;
        int64_t offs_boot;
        int64_t freq_scaled_ppb;
        int64_t tai_offset_ns;
        uint32_t shift;
        uint32_t realtime_generation;
        bool realtime_set;
        bool boottime_complete;
        bool suspended;
        bool tai_valid;
    };

    struct reading
    {
        int64_t mono;
        int64_t raw;
        int64_t offs_real;
        int64_t offs_boot;
        int64_t tai_offset_ns;
        bool tai_valid;
    };

    struct scale_params
    {
        uint64_t mult;
        uint64_t max_delta;
        uint64_t late_ticks; ///< Counter delta that marks an update as late.
        uint32_t shift;
    };

    [[nodiscard]] result<scale_params> scale_for(uint64_t hz) const noexcept;
    [[nodiscard]] static int64_t project(int64_t base, uint64_t frac, uint64_t delta, uint64_t mult,
                                         uint32_t shift, uint64_t max_delta) noexcept;
    [[nodiscard]] reading read_snapshot() const noexcept;
    [[nodiscard]] bool try_read_snapshot(reading& out, uint32_t attempts) const noexcept;
    [[nodiscard]] reading reading_from(const state& s, uint64_t now) const noexcept;
    [[nodiscard]] static result<nanoseconds> select(const reading& r, clock_id id) noexcept;
    void accumulate(state& s, uint64_t now) noexcept;
    [[nodiscard]] uint64_t begin_write() noexcept;
    void end_write() noexcept;
    void publish() noexcept;
    void publish_quality() noexcept;

    const clocksource::clocksource& m_source;
    core::lock_interface& m_lock;
    timekeeper_config m_config;
    uint64_t m_suspend_cycle{0};
    uint64_t m_late_ticks{0};
    // One tick in ns, rounded up (at most 1e9 for a 1 Hz counter). 32-bit so it is lock-free on
    // every target, including Cortex-M without 64-bit atomics.
    std::atomic<uint32_t> m_resolution_ns{0};
    state m_shadow{};
    clock_quality m_quality_shadow{};
    timekeeper_stats m_stats{};
    // Hot read state and the cold quality record are published separately so clock reads copy
    // only what they need.
    core::seqlock<state> m_published;
    core::seqlock<clock_quality> m_quality;
};

} // namespace chronos::timekeeping
