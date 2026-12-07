// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/temperature.hpp"

#include "chronos/discipline/detail/wide_math.hpp"

namespace chronos::discipline
{

frequency_offset temperature_model::correction(int32_t t_mdegc) const noexcept
{
    // |d| <= 200 degC keeps |quadratic * d^2| within 128 bits for any coefficient.
    const int64_t d = detail::clamp_symmetric(int64_t{t_mdegc} - int64_t{reference_mdegc}, 200'000);
    const detail::wide lin = detail::mul(linear_per_degc, d);
    // quadratic * d^2 / 1e6: d^2 < 2^66 would overflow int64, so split as (q * d) * d.
    const detail::wide quad =
        detail::mul(detail::mul(quadratic_per_degc2, d), detail::magnitude_of(d));
    const detail::wide quad_signed = (d < 0) ? detail::negate(quad) : quad;
    const int64_t a = detail::div_nearest(lin, 1000U);
    const int64_t b = detail::div_nearest(quad_signed, 1'000'000U);
    const int64_t limit = (max_correction.scaled_ppb < 0) ? 0 : max_correction.scaled_ppb;
    return frequency_offset{detail::clamp_symmetric(detail::add_sat(a, b), limit)};
}

} // namespace chronos::discipline
