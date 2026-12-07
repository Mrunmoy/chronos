// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file servo.hpp
/// @brief Offset/frequency estimator and loop filter (fixed-point, no FPU).
///
/// Design (behaviour derived from the RFC 5905 §11.3 / Appendix A.5.5.6 discipline, the RFC
/// 1589 kernel PLL, and linuxptp pi.c at 227bbd4; independently implemented):
///
/// * Acquisition (NTP "FREQ" state, linuxptp "count 1"): with the clock left untouched, the
///   offsets of @ref servo_config::acquisition_samples samples spanning at least
///   @ref servo_config::acquisition_min_span are fitted by least squares; the slope is the
///   frequency error and is added to the frequency estimate in one step. Regression instead of
///   two-point differencing (chrony-style) makes the first estimate robust to white noise.
/// * Tracking: a type-II loop. The returned phase is the full measured offset; the caller
///   removes it by slewing at offset / tau (see @ref slewer). The frequency integrates
///   offset * mu / (4 tau^2) for update intervals mu <= tau, which with the slewer's
///   proportional term gives a critically damped loop with natural frequency 1 / (2 tau).
///   For sparse updates (mu > tau, the slewer has removed the previous offset entirely) the
///   integral switches to offset / (4 mu): an FLL step removing 1/4 of the frequency error per
///   update, stable for any update interval (the role of NTP's FLL above the Allan intercept).
/// * Anti-windup: the frequency is clamped to +/- max_frequency, and the integral is frozen
///   for updates the caller marks as taken while the phase correction was rate-limited.
///
/// Fixed-point formats: offsets in ns (int64), frequencies in frequency_offset units
/// (ppb << 16). All divisions round half away from zero with 128-bit intermediates; the
/// arithmetic is reproduced exactly by tools/refgen/discipline_servo_model.py.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <array>
#include <cstdint>

namespace chronos::discipline
{

/// @brief Largest |offset| the servo integrates (about 19.5 h); larger inputs are clamped.
inline constexpr int64_t k_servo_max_offset_ns = int64_t{1} << 46;
/// @brief Upper bound on servo_config::acquisition_samples.
inline constexpr uint8_t k_max_acquisition_samples = 16U;
/// @brief Longest span an acquisition fit covers (2^24 ms, about 4.66 h); older samples drop.
inline constexpr int64_t k_max_acquisition_span_ns = (int64_t{1} << 24) * 1'000'000;
/// @brief Largest time constant (keeps 4e9 * tau^2 within 64 bits).
inline constexpr uint32_t k_max_time_constant_s = 65535U;

struct servo_config
{
    uint32_t time_constant_s{32}; ///< Loop time constant tau (1..65535 s).
    frequency_offset max_frequency{frequency_offset::from_ppb(500'000)}; ///< Clamp.
    uint8_t acquisition_samples{4}; ///< Samples in the first fit (2..16).
    nanoseconds acquisition_min_span{std::chrono::seconds{16}}; ///< Minimum fit span (>= 1 ms).
};

enum class servo_mode : uint8_t
{
    acquiring, ///< Collecting samples for the initial frequency estimate; do not steer phase.
    tracking,  ///< Loop closed: apply frequency, slew phase.
};

/// @brief What the servo did with one sample.
enum class servo_action : uint8_t
{
    ignored,   ///< Sample not newer than the previous one; nothing changed.
    collected, ///< Stored for acquisition; frequency unchanged, do not slew.
    acquired,  ///< Acquisition fit completed: new frequency, slew the returned phase.
    updated,   ///< Tracking update: new frequency, slew the returned phase.
};

struct servo_input
{
    nanoseconds local{0};      ///< Monotonic instant of the measurement.
    nanoseconds offset{0};     ///< Reference minus local realtime at @ref local.
    bool hold_integral{false}; ///< Freeze the frequency integral (phase correction saturated).
};

struct servo_output
{
    servo_action action{servo_action::ignored};
    frequency_offset frequency{}; ///< Frequency estimate to apply (oscillator correction).
    nanoseconds phase{0};         ///< Offset to slew out (valid for acquired/updated).
};

/// @brief Interface so the discipline engine can run either the fixed-point servo or the
///        optional floating-point variant.
class servo
{
public:
    /// @brief Discard all state; start acquiring around frequency @p f. When @p known, skip
    ///        acquisition (frequency imported from calibration, NTP "FSET").
    virtual void reset(frequency_offset f, bool known) noexcept = 0;
    [[nodiscard]] virtual servo_output update(const servo_input& in) noexcept = 0;
    /// @brief The clock's phase was stepped: forget the previous sample (no integral across a
    ///        step) and restart acquisition if acquiring.
    virtual void notify_step() noexcept = 0;
    [[nodiscard]] virtual frequency_offset frequency() const noexcept = 0;
    [[nodiscard]] virtual servo_mode mode() const noexcept = 0;

protected:
    ~servo() = default;
};

/// @brief Fixed-point PI/FLL servo with least-squares acquisition. No floating point.
class pi_servo final : public servo
{
public:
    explicit pi_servo(const servo_config& cfg = {}) noexcept;

    /// @return errc::invalid_argument for an unusable configuration.
    [[nodiscard]] static errc validate(const servo_config& cfg) noexcept;

    void reset(frequency_offset f, bool known) noexcept override;
    [[nodiscard]] servo_output update(const servo_input& in) noexcept override;
    void notify_step() noexcept override;
    [[nodiscard]] frequency_offset frequency() const noexcept override
    {
        return frequency_offset{m_freq};
    }
    [[nodiscard]] servo_mode mode() const noexcept override
    {
        return m_mode;
    }
    [[nodiscard]] const servo_config& config() const noexcept
    {
        return m_cfg;
    }

    /// @brief Integral increment for one tracking update (exposed for reference checks).
    [[nodiscard]] static int64_t integral_step(int64_t offset_ns, int64_t interval_ns,
                                               uint32_t time_constant_s) noexcept;
    /// @brief Least-squares slope (ppb << 16) of offsets[i] against locals[i].
    [[nodiscard]] static int64_t fit_slope(const int64_t* locals, const int64_t* offsets,
                                           uint32_t count) noexcept;

private:
    [[nodiscard]] servo_output acquire(int64_t local, int64_t offset) noexcept;
    [[nodiscard]] servo_output track(int64_t local, int64_t offset, bool hold) noexcept;

    servo_config m_cfg;
    servo_mode m_mode{servo_mode::acquiring};
    int64_t m_freq{0};
    int64_t m_last_local{0};
    bool m_has_last{false};
    uint32_t m_count{0};
    std::array<int64_t, k_max_acquisition_samples> m_locals{};
    std::array<int64_t, k_max_acquisition_samples> m_offsets{};
};

} // namespace chronos::discipline
