// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/discipline/servo.hpp"
#include "chronos/discipline/servo_float.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <random>

namespace chronos::discipline
{
namespace
{

using namespace std::chrono_literals;

// The float variant follows the fixed-point servo to within the fixed-point quantisation
// (whole-ms fit abscissa, 0.5 LSB per integral step) on a noisy closed-loop-like sequence.
TEST(float_servo, tracks_the_fixed_point_servo)
{
    const servo_config cfg{16, frequency_offset::from_ppb(500'000), 4, 8s};
    pi_servo fixed(cfg);
    float_pi_servo flt(cfg);
    fixed.reset(frequency_offset{}, false);
    flt.reset(frequency_offset{}, false);
    std::mt19937_64 rng(3);
    std::normal_distribution<double> noise(0.0, 500.0);
    double phase = 0.0;
    int64_t t = 0;
    double worst = 0.0;
    for (int k = 0; k < 2000; ++k)
    {
        t += (k < 500) ? 1'000'000'000 : 64'000'000'000;
        phase += 4e-5 * ((k < 500) ? 1e9 : 64e9) * ((k < 20) ? 1.0 : 0.001);
        const servo_input in{nanoseconds{t}, nanoseconds{static_cast<int64_t>(phase + noise(rng))},
                             (k % 17) == 3};
        const servo_output a = fixed.update(in);
        const servo_output b = flt.update(in);
        ASSERT_EQ(a.action, b.action);
        worst = std::max(
            worst, std::fabs(static_cast<double>(a.frequency.scaled_ppb - b.frequency.scaled_ppb)));
    }
    EXPECT_LT(worst / 65536.0, 0.05); // ppb
}

} // namespace
} // namespace chronos::discipline
