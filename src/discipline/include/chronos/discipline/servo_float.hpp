// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file servo_float.hpp
/// @brief Optional floating-point variant of @ref chronos::discipline::pi_servo.
///
/// Same algorithm (servo.hpp) in double precision, without the fixed-point quantisation of
/// the fit abscissa or the integral steps. Built only with CHRONOS_DISCIPLINE_FLOAT; the
/// default build and the engine's built-in servo use no floating point. Inject it through
/// discipline_engine's servo reference.

#pragma once

#if defined(CHRONOS_DISCIPLINE_FLOAT)

#include "chronos/discipline/servo.hpp"

#include <array>
#include <cstdint>

namespace chronos::discipline
{

class float_pi_servo final : public servo
{
public:
    explicit float_pi_servo(const servo_config& cfg = {}) noexcept
        : m_cfg(cfg)
    {
    }

    void reset(frequency_offset f, bool known) noexcept override;
    [[nodiscard]] servo_output update(const servo_input& in) noexcept override;
    void notify_step() noexcept override;
    [[nodiscard]] frequency_offset frequency() const noexcept override;
    [[nodiscard]] servo_mode mode() const noexcept override
    {
        return m_mode;
    }

private:
    servo_config m_cfg;
    servo_mode m_mode{servo_mode::acquiring};
    double m_freq_ppb{0.0};
    int64_t m_last_local{0};
    bool m_has_last{false};
    uint32_t m_count{0};
    std::array<int64_t, k_max_acquisition_samples> m_locals{};
    std::array<int64_t, k_max_acquisition_samples> m_offsets{};
};

} // namespace chronos::discipline

#endif
