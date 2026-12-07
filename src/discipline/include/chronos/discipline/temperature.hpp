// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file temperature.hpp
/// @brief Optional oscillator temperature compensation hook.
///
/// The integrator injects a sensor and a polynomial model of the frequency correction needed
/// at a temperature (from characterisation, a crystal datasheet's turnover curve, or an
/// offline fit). The discipline adds the model's correction to its own estimate, so the servo
/// only has to track what the model does not explain, and holdover follows temperature.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/core/time.hpp"

#include <cstdint>

namespace chronos::discipline
{

/// @brief Temperature source. Called from the discipline's service context.
class temperature_sensor
{
public:
    /// @return Temperature in milli-degrees Celsius, or an error if unavailable.
    [[nodiscard]] virtual result<int32_t> read_mdegc() noexcept = 0;

protected:
    ~temperature_sensor() = default;
};

/// @brief correction(T) = linear * d + quadratic * d^2 with d = (T - reference) in degC,
///        clamped to +/- max_correction. Coefficients in frequency_offset units per degC and
///        per degC^2. The result is the rate correction to *apply* (positive speeds the clock
///        up), i.e. the negative of the oscillator's own deviation.
struct temperature_model
{
    int32_t reference_mdegc{25'000};
    int64_t linear_per_degc{0};
    int64_t quadratic_per_degc2{0};
    frequency_offset max_correction{frequency_offset::from_ppb(50'000)};

    [[nodiscard]] frequency_offset correction(int32_t t_mdegc) const noexcept;
};

} // namespace chronos::discipline
