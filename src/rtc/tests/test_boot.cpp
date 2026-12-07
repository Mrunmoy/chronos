// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/rtc/boot.hpp"
#include "fake_rtc.hpp"

#include <gtest/gtest.h>

namespace chronos::rtc
{
namespace
{

using namespace std::chrono_literals;

constexpr int64_t k_t0 = 1'800'000'000; // 2027-01-15

struct boot_fixture : ::testing::Test
{
    test::fake_rtc rtc;
    test::stepping_clock clocks;
    persistent_state state{};

    void SetUp() override
    {
        rtc.value.format = rtc_format::seconds;
        rtc.value.seconds = k_t0;
        rtc.device_info.resolution = 1s;
        rtc.device_info.drift_bound_ppb = 20'000; // 20 ppm crystal
        clocks.now = monotonic_time{5s};
        clocks.step = 2ms;
    }
};

TEST_F(boot_fixture, never_set_rtc_gives_unbounded_unsynchronised_time)
{
    const boot_estimate e = estimate_boot_time(rtc, clocks, nullptr).value();
    EXPECT_EQ(e.source, boot_source::rtc);
    EXPECT_EQ(e.time.time_since_epoch(), seconds{k_t0} + 500ms); // midpoint of the RTC second
    EXPECT_EQ(e.at, monotonic_time{5s + 1ms});                   // midpoint of the read window
    EXPECT_EQ(e.uncertainty, nanoseconds::max());
    EXPECT_EQ(e.quality.state, sync_state::unsynchronised);
    EXPECT_EQ(e.quality.trust, trust_level::untrusted);
    EXPECT_EQ(e.quality.max_error, nanoseconds::max());
    EXPECT_FALSE(e.quality.tai_offset_valid);
    EXPECT_EQ(rtc.reads, 1);
}

TEST_F(boot_fixture, uncertainty_grows_with_age_since_last_set)
{
    state.rtc_set_valid = true;
    state.rtc_set_uncertainty = 10ms;
    for (const int64_t days : {0, 1, 30, 365})
    {
        state.rtc_last_set = calendar::posix_instant{k_t0 - days * 86'400, 0};
        const boot_estimate e = estimate_boot_time(rtc, clocks, &state).value();
        // 0.5 s resolution + 1 ms window + 10 ms set error + 20 ppm x age.
        const nanoseconds drift{days * 86'400 * 20'000};
        EXPECT_EQ(e.uncertainty, 500ms + 1ms + 10ms + drift) << days;
        EXPECT_EQ(e.quality.max_error, e.uncertainty);
        EXPECT_EQ(e.quality.state, sync_state::unsynchronised);
    }
}

TEST_F(boot_fixture, calibration_corrects_and_narrows)
{
    state.rtc_set_valid = true;
    state.rtc_last_set = calendar::posix_instant{k_t0 - 1'000'000, 0};
    state.rtc_set_uncertainty = 0ns;
    state.rtc_calibration_valid = true;
    state.rtc_frequency = frequency_offset::from_ppb(10'000); // runs 10 ppm fast
    state.rtc_frequency_uncertainty = frequency_offset::from_ppb(1'000);
    rtc.device_info.resolution = 1ms;
    const boot_estimate e = estimate_boot_time(rtc, clocks, &state).value();
    // RTC elapsed 1e6 s; true elapsed = 1e6 / (1 + 1e-5) => correction 9.9999000... s.
    const nanoseconds correction{9'999'900'000};
    EXPECT_NEAR(static_cast<double>(
                    (seconds{k_t0} + 500us - correction - e.time.time_since_epoch()).count()),
                0.0, 1.0);
    EXPECT_EQ(e.uncertainty, 500us + 1ms + 1s); // 1 ppm x 1e6 s
}

TEST_F(boot_fixture, broken_down_rtc)
{
    rtc.value.format = rtc_format::broken_down;
    rtc.value.civil = calendar::civil_time{2027, 1, 15, 8, 0, 0, 0};
    const boot_estimate e = estimate_boot_time(rtc, clocks, nullptr).value();
    EXPECT_EQ(e.time.time_since_epoch(), seconds{k_t0} + 500ms);
    rtc.value.civil.second = 60;
    EXPECT_EQ(estimate_boot_time(rtc, clocks, nullptr).error(), errc::rejected);
}

TEST_F(boot_fixture, invalid_or_implausible_rtc_is_rejected)
{
    rtc.status.oscillator_stopped = true;
    EXPECT_EQ(estimate_boot_time(rtc, clocks, nullptr).error(), errc::invalid_state);
    rtc.status = rtc_status{false, false, false};
    EXPECT_EQ(estimate_boot_time(rtc, clocks, nullptr).error(), errc::invalid_state);
    rtc.status = rtc_status{true, false, false};
    rtc.read_error = errc::timeout;
    EXPECT_EQ(estimate_boot_time(rtc, clocks, nullptr).error(), errc::timeout);
    rtc.read_error = errc::ok;

    boot_config cfg{};
    cfg.earliest_plausible = calendar::posix_instant{k_t0 + 1, 0}; // built after the RTC's time
    EXPECT_EQ(estimate_boot_time(rtc, clocks, nullptr, cfg).error(), errc::rejected);
    cfg = boot_config{};
    cfg.latest_plausible = calendar::posix_instant{k_t0 - 1, 0};
    EXPECT_EQ(estimate_boot_time(rtc, clocks, nullptr, cfg).error(), errc::rejected);
}

TEST_F(boot_fixture, rtc_behind_last_known_good_falls_back)
{
    state.last_known_good_valid = true;
    state.last_known_good = calendar::posix_instant{k_t0 + 3'600, 0};
    state.last_known_good_uncertainty = 1s;
    boot_config cfg{};
    const boot_estimate e = estimate_boot_time(rtc, clocks, &state, cfg).value();
    EXPECT_EQ(e.source, boot_source::last_known_good);
    EXPECT_EQ(e.rtc_error, errc::rejected);
    EXPECT_EQ(e.time.time_since_epoch(), seconds{k_t0 + 3'600});
    EXPECT_EQ(e.uncertainty, nanoseconds::max());
    EXPECT_EQ(e.quality.state, sync_state::unsynchronised);
    cfg.use_last_known_good_fallback = false;
    EXPECT_EQ(estimate_boot_time(rtc, clocks, &state, cfg).error(), errc::rejected);
    // Within uncertainty + tolerance the RTC is still believed.
    state.last_known_good = calendar::posix_instant{k_t0 + 2, 0};
    EXPECT_EQ(estimate_boot_time(rtc, clocks, &state).value().source, boot_source::rtc);
}

TEST_F(boot_fixture, rtc_earlier_than_its_last_set_is_rejected)
{
    state.rtc_set_valid = true;
    state.rtc_last_set = calendar::posix_instant{k_t0 + 100, 0};
    state.rtc_set_uncertainty = 1s;
    EXPECT_EQ(estimate_boot_time(rtc, clocks, &state).error(), errc::rejected);
    state.rtc_last_set = calendar::posix_instant{k_t0 + 1, 0}; // within tolerance
    EXPECT_TRUE(estimate_boot_time(rtc, clocks, &state).has_value());
}

struct recording_clock
{
    monotonic_time mono{};
    realtime_time set{};
    clock_quality quality{};
    errc result{errc::ok};

    [[nodiscard]] monotonic_time monotonic_now() const noexcept
    {
        return mono;
    }
    [[nodiscard]] errc set_realtime(realtime_time t) noexcept
    {
        set = t;
        return result;
    }
    void set_quality(const clock_quality& q) noexcept
    {
        quality = q;
    }
};

TEST_F(boot_fixture, apply_advances_by_elapsed_monotonic)
{
    const boot_estimate e = estimate_boot_time(rtc, clocks, nullptr).value();
    recording_clock c;
    c.mono = e.at + 250ms;
    ASSERT_EQ(apply_boot_estimate(c, e), errc::ok);
    EXPECT_EQ(c.set, e.time + 250ms);
    EXPECT_EQ(c.quality.state, sync_state::unsynchronised);
    c.result = errc::rejected;
    c.quality = clock_quality{};
    EXPECT_EQ(apply_boot_estimate(c, e), errc::rejected);
    EXPECT_EQ(c.quality.state, sync_state::uninitialised); // not published on failure
    c.mono = e.at - 1ns;
    EXPECT_EQ(apply_boot_estimate(c, e), errc::overflow);
}

} // namespace
} // namespace chronos::rtc
