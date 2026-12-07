// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/gnss/pulse_matcher.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace chronos::gnss
{
namespace
{

constexpr int64_t k_ms = 1'000'000;
constexpr int64_t k_s = 1'000'000'000;
// 2016-12-31T23:59:50Z: ten seconds before the last leap second insertion.
constexpr int64_t k_utc0 = 1'483'228'790;
constexpr int64_t k_t0 = 100 * k_s;

monotonic_time pulse_time(int64_t k)
{
    return monotonic_time{nanoseconds{k_t0 + k * k_s}};
}

pps_pulse pulse(int64_t k, uint32_t generation = 1)
{
    return pps_pulse{pulse_time(k), static_cast<uint64_t>(k), generation, 0, nanoseconds{0}};
}

time_message message(int64_t utc_s, monotonic_time received,
                     fix_validity v = fix_validity::valid)
{
    time_message m;
    m.received = received;
    m.utc = realtime_time{nanoseconds{utc_s * k_s}};
    m.validity = v;
    return m;
}

monotonic_time after(int64_t k, int64_t ms)
{
    return pulse_time(k) + nanoseconds{ms * k_ms};
}

std::vector<labelled_pulse> drain(pulse_matcher& m)
{
    std::vector<labelled_pulse> v;
    labelled_pulse p;
    while (m.pop(p))
    {
        v.push_back(p);
    }
    return v;
}

int64_t label_s(const labelled_pulse& p)
{
    return p.label.time_since_epoch().count() / k_s;
}

class fake_clock final : public core::clock_reader
{
public:
    monotonic_time monotonic_now() const noexcept override
    {
        return {};
    }
    realtime_time realtime_now() const noexcept override
    {
        return {};
    }
    realtime_time to_realtime(monotonic_time t) const noexcept override
    {
        return realtime_time{t.time_since_epoch() + offset};
    }
    clock_quality quality() const noexcept override
    {
        return q;
    }
    nanoseconds offset{0};
    clock_quality q{};
};

/// Feed pulses 0..n-1 with a message @p delay_ms after (or before, if negative) each.
std::vector<labelled_pulse> run(pulse_matcher& m, int64_t from, int64_t to, int64_t delay_ms,
                                int64_t label_shift_s = 0)
{
    for (int64_t k = from; k < to; ++k)
    {
        if (delay_ms >= 0)
        {
            m.on_pulse(pulse(k));
            m.on_message(message(k_utc0 + k + label_shift_s, after(k, delay_ms)));
        }
        else
        {
            m.on_message(message(k_utc0 + k + label_shift_s, after(k, delay_ms)));
            m.on_pulse(pulse(k));
        }
    }
    m.service(after(to, 0));
    return drain(m);
}

TEST(pulse_matcher, message_after_pulse_is_labelled_after_confirmation)
{
    pulse_matcher m(matcher_config{});
    const auto out = run(m, 0, 8, 150);
    ASSERT_EQ(out.size(), 8U);
    for (int64_t k = 0; k < 8; ++k)
    {
        const auto& p = out[static_cast<std::size_t>(k)];
        EXPECT_EQ(p.pulse.index, static_cast<uint64_t>(k));
        if (k < 2)
        {
            EXPECT_EQ(p.kind, label_kind::unlabelled);
        }
        else
        {
            EXPECT_EQ(p.kind, label_kind::paired);
            EXPECT_EQ(label_s(p), k_utc0 + k);
        }
    }
    EXPECT_EQ(m.state(), association_state::confirmed);
    EXPECT_EQ(m.statistics().pairs, 8U);
    EXPECT_EQ(m.statistics().labelled, 6U);
}

TEST(pulse_matcher, delivery_order_does_not_matter_within_grace)
{
    pulse_matcher m(matcher_config{});
    for (int64_t k = 0; k < 6; ++k)
    {
        // Message (received 20 ms after the pulse) is delivered before the pulse capture.
        m.on_message(message(k_utc0 + k, after(k, 20)));
        m.on_pulse(pulse(k));
    }
    m.service(after(6, 0));
    const auto out = drain(m);
    ASSERT_EQ(out.size(), 6U);
    EXPECT_EQ(out[5].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[5]), k_utc0 + 5);
    EXPECT_EQ(m.statistics().unpaired_messages, 0U);
}

TEST(pulse_matcher, message_before_pulse_labels_next_pulse)
{
    matcher_config c;
    c.relation = label_relation::message_precedes_pulse;
    c.min_delay = nanoseconds{10 * k_ms};
    c.max_delay = nanoseconds{500 * k_ms};
    pulse_matcher m(c);
    const auto out = run(m, 0, 6, -300);
    ASSERT_EQ(out.size(), 6U);
    EXPECT_EQ(out[5].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[5]), k_utc0 + 5);
    // A message arriving after its pulse in this mode is late, not misassociated.
    m.on_pulse(pulse(6));
    m.on_message(message(k_utc0 + 6, after(6, 5)));
    m.service(after(7, 0));
    const auto late = drain(m);
    ASSERT_EQ(late.size(), 1U);
    EXPECT_EQ(late[0].kind, label_kind::unlabelled);
    EXPECT_EQ(m.statistics().late_messages, 1U);
    EXPECT_EQ(m.statistics().missing_messages, 1U);
}

TEST(pulse_matcher, wrong_relation_is_caught_by_window_or_cross_check)
{
    // Receiver sends "next pulse" messages 100 ms before the pulse; matcher configured for
    // message-after-pulse with a 950 ms window pairs each with the previous pulse: every label
    // is consistently one second ahead. Self-consistency cannot see this...
    matcher_config wide;
    wide.max_delay = nanoseconds{950 * k_ms};
    pulse_matcher blind(wide);
    auto out = run(blind, 0, 6, -100);
    ASSERT_EQ(out.size(), 6U);
    EXPECT_EQ(out[4].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[4]), k_utc0 + 4 + 1);

    // ...an independent synchronised clock can:
    fake_clock clk;
    clk.offset = nanoseconds{k_utc0 * k_s - k_t0 + 3 * k_ms};
    clk.q.state = sync_state::synchronised;
    clk.q.max_error = nanoseconds{50 * k_ms};
    pulse_matcher checked(wide, &clk);
    out = run(checked, 0, 6, -100);
    for (const auto& p : out)
    {
        EXPECT_EQ(p.kind, label_kind::unlabelled);
    }
    EXPECT_GE(checked.statistics().cross_check_failures, 5U);
    // The same clock accepts correct labels.
    pulse_matcher ok(matcher_config{}, &clk);
    out = run(ok, 0, 6, 150);
    EXPECT_EQ(out.back().kind, label_kind::paired);
    EXPECT_EQ(ok.statistics().cross_check_failures, 0U);
    // A clock that is not trustworthy enough is ignored, not used to reject.
    clk.q.max_error = nanoseconds{450 * k_ms};
    pulse_matcher loose(wide, &clk);
    out = run(loose, 0, 6, -100);
    EXPECT_EQ(loose.statistics().cross_check_failures, 0U);

    // ...and a window that excludes the ambiguous region fails safe: no labels at all.
    matcher_config narrow;
    narrow.max_delay = nanoseconds{800 * k_ms};
    pulse_matcher safe(narrow);
    out = run(safe, 0, 6, -100);
    for (const auto& p : out)
    {
        EXPECT_EQ(p.kind, label_kind::unlabelled);
    }
    EXPECT_GE(safe.statistics().late_messages, 4U);
}

TEST(pulse_matcher, delayed_metadata_and_missing_messages_use_bounded_flywheel)
{
    matcher_config c;
    c.max_flywheel = 2;
    pulse_matcher m(c);
    (void)run(m, 0, 5, 150);
    // Pulse 5: its message arrives 950 ms late (beyond max_delay 900 ms).
    m.on_pulse(pulse(5));
    m.on_message(message(k_utc0 + 5, after(5, 950)));
    // Pulses 6, 7: no messages at all.
    m.on_pulse(pulse(6));
    m.on_pulse(pulse(7));
    m.service(after(8, 0));
    auto out = drain(m);
    ASSERT_EQ(out.size(), 3U);
    EXPECT_EQ(out[0].kind, label_kind::flywheel);
    EXPECT_EQ(label_s(out[0]), k_utc0 + 5);
    EXPECT_EQ(out[1].kind, label_kind::flywheel);
    EXPECT_EQ(label_s(out[1]), k_utc0 + 6);
    EXPECT_EQ(out[2].kind, label_kind::unlabelled); // flywheel budget exhausted
    EXPECT_EQ(m.statistics().late_messages, 1U);
    EXPECT_EQ(m.statistics().missing_messages, 3U);
    // A paired label restores the budget.
    out = run(m, 8, 10, 150);
    EXPECT_EQ(out.back().kind, label_kind::paired);
    m.on_pulse(pulse(10));
    m.service(after(11, 0));
    out = drain(m);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].kind, label_kind::flywheel);
    // Default config: no flywheel.
    pulse_matcher strict(matcher_config{});
    (void)run(strict, 0, 5, 150);
    strict.on_pulse(pulse(5));
    strict.service(after(6, 0));
    out = drain(strict);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].kind, label_kind::unlabelled);
}

TEST(pulse_matcher, missing_pulse_leaves_message_unpaired)
{
    pulse_matcher m(matcher_config{});
    (void)run(m, 0, 4, 150);
    m.on_message(message(k_utc0 + 4, after(4, 150))); // pulse 4 never captured
    m.on_pulse(pulse(5));
    m.on_message(message(k_utc0 + 5, after(5, 150)));
    m.service(after(6, 0));
    const auto out = drain(m);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[0]), k_utc0 + 5);
    EXPECT_EQ(m.statistics().unpaired_messages, 1U);
}

TEST(pulse_matcher, off_by_one_label_is_rejected_and_persistent_shift_rebases)
{
    pulse_matcher m(matcher_config{});
    (void)run(m, 0, 5, 150);
    // One epoch mislabelled (+1 s).
    auto out = run(m, 5, 6, 150, 1);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].kind, label_kind::unlabelled);
    EXPECT_EQ(m.state(), association_state::inconsistent);
    EXPECT_EQ(m.statistics().wrong_second, 1U);
    out = run(m, 6, 7, 150);
    EXPECT_EQ(out[0].kind, label_kind::paired);
    EXPECT_EQ(m.state(), association_state::confirmed);
    // Receiver steps its time by -1 s for good: two rejected, third rebases.
    out = run(m, 7, 11, 150, -1);
    ASSERT_EQ(out.size(), 4U);
    EXPECT_EQ(out[0].kind, label_kind::unlabelled);
    EXPECT_EQ(out[1].kind, label_kind::unlabelled);
    EXPECT_EQ(out[2].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[2]), k_utc0 + 9 - 1);
    EXPECT_EQ(out[3].kind, label_kind::paired);
    EXPECT_EQ(m.statistics().rebased, 1U);
    EXPECT_EQ(m.statistics().wrong_second, 4U);
}

TEST(pulse_matcher, invalid_or_unknown_fix_never_labels)
{
    pulse_matcher m(matcher_config{});
    (void)run(m, 0, 5, 150);
    for (int64_t k = 5; k < 8; ++k)
    {
        m.on_pulse(pulse(k));
        m.on_message(message(k_utc0 + k, after(k, 150), fix_validity::invalid));
    }
    m.service(after(8, 0));
    auto out = drain(m);
    for (const auto& p : out)
    {
        EXPECT_EQ(p.kind, label_kind::unlabelled);
    }
    EXPECT_EQ(m.state(), association_state::no_fix);
    EXPECT_EQ(m.statistics().no_fix, 3U);
    // Fix regained: confirmation starts over.
    out = run(m, 8, 11, 150);
    EXPECT_EQ(out[0].kind, label_kind::unlabelled);
    EXPECT_EQ(out[1].kind, label_kind::unlabelled);
    EXPECT_EQ(out[2].kind, label_kind::paired);

    pulse_matcher u(matcher_config{});
    for (int64_t k = 0; k < 4; ++k)
    {
        u.on_pulse(pulse(k));
        u.on_message(message(k_utc0 + k, after(k, 150), fix_validity::unknown));
    }
    u.service(after(5, 0));
    EXPECT_EQ(u.statistics().labelled, 0U);
    matcher_config acc;
    acc.accept_unknown_validity = true;
    pulse_matcher a(acc);
    for (int64_t k = 0; k < 4; ++k)
    {
        a.on_pulse(pulse(k));
        a.on_message(message(k_utc0 + k, after(k, 150), fix_validity::unknown));
    }
    a.service(after(5, 0));
    EXPECT_EQ(a.statistics().labelled, 2U);
}

TEST(pulse_matcher, leap_second_insertion_with_60_label)
{
    pulse_matcher m(matcher_config{});
    // Pulses 0..9 label 23:59:50 .. 23:59:59; pulse 10 is 23:59:60; pulse 11 is 00:00:00.
    (void)run(m, 0, 10, 150);
    m.on_pulse(pulse(10));
    time_message leap = message(k_utc0 + 9, after(10, 150));
    leap.leap_second_label = true;
    m.on_message(leap);
    for (int64_t k = 11; k < 14; ++k)
    {
        m.on_pulse(pulse(k));
        m.on_message(message(k_utc0 + k - 1, after(k, 150)));
    }
    m.service(after(14, 0));
    const auto out = drain(m);
    ASSERT_EQ(out.size(), 4U);
    EXPECT_EQ(out[0].kind, label_kind::unlabelled); // 23:59:60 not representable
    EXPECT_EQ(out[1].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[1]), 1'483'228'800); // 2017-01-01T00:00:00Z
    EXPECT_EQ(label_s(out[3]), 1'483'228'802);
    EXPECT_EQ(m.statistics().leap_shifts, 1U);
    EXPECT_EQ(m.statistics().wrong_second, 0U);
    EXPECT_EQ(m.statistics().leap_labels_skipped, 1U);
}

TEST(pulse_matcher, leap_second_insertion_announced_with_repeated_59)
{
    pulse_matcher m(matcher_config{});
    std::vector<labelled_pulse> out;
    const auto collect = [&] {
        for (const auto& p : drain(m))
        {
            out.push_back(p);
        }
    };
    for (int64_t k = 0; k < 10; ++k)
    {
        m.on_pulse(pulse(k));
        time_message msg = message(k_utc0 + k, after(k, 150));
        msg.leap = leap_indicator::insert;
        msg.gps_utc_valid = true;
        msg.gps_minus_utc_s = 17;
        m.on_message(msg);
        collect();
    }
    // Receiver repeats 23:59:59 for the inserted second, then 00:00:00 (announcement cleared).
    m.on_pulse(pulse(10));
    m.on_message(message(k_utc0 + 9, after(10, 150)));
    collect();
    for (int64_t k = 11; k < 13; ++k)
    {
        m.on_pulse(pulse(k));
        time_message msg = message(k_utc0 + k - 1, after(k, 150));
        msg.leap = leap_indicator::none;
        msg.gps_utc_valid = true;
        msg.gps_minus_utc_s = 18;
        m.on_message(msg);
        collect();
    }
    m.service(after(13, 0));
    collect();
    ASSERT_EQ(out.size(), 13U);
    EXPECT_EQ(out[9].leap, leap_indicator::insert);
    EXPECT_EQ(out[9].gps_minus_utc_s, 17);
    EXPECT_EQ(out[10].kind, label_kind::unlabelled); // repeated 59: wrong second
    EXPECT_EQ(out[11].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[11]), 1'483'228'800);
    EXPECT_EQ(out[11].gps_minus_utc_s, 18);
    EXPECT_EQ(m.statistics().leap_shifts, 1U);
}

TEST(pulse_matcher, leap_second_deletion_announced)
{
    pulse_matcher m(matcher_config{});
    std::vector<labelled_pulse> out;
    const auto collect = [&] {
        for (const auto& p : drain(m))
        {
            out.push_back(p);
        }
    };
    for (int64_t k = 0; k < 9; ++k)
    {
        m.on_pulse(pulse(k));
        time_message msg = message(k_utc0 + k, after(k, 150));
        msg.leap = leap_indicator::remove;
        m.on_message(msg);
        collect();
    }
    // 23:59:58 is followed directly by 00:00:00.
    for (int64_t k = 9; k < 11; ++k)
    {
        m.on_pulse(pulse(k));
        m.on_message(message(k_utc0 + k + 1, after(k, 150)));
        collect();
    }
    m.service(after(11, 0));
    collect();
    EXPECT_EQ(out[9].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[9]), 1'483'228'800);
    EXPECT_EQ(m.statistics().leap_shifts, 1U);
    EXPECT_EQ(m.statistics().wrong_second, 0U);
    // Without an announcement the same jump is a wrong second.
    pulse_matcher n(matcher_config{});
    (void)run(n, 0, 9, 150);
    (void)run(n, 9, 10, 150, 1);
    EXPECT_EQ(n.statistics().wrong_second, 1U);
}

TEST(pulse_matcher, conflicting_duplicate_and_ambiguous_messages)
{
    pulse_matcher m(matcher_config{});
    (void)run(m, 0, 4, 150);
    m.on_pulse(pulse(4));
    m.on_message(message(k_utc0 + 4, after(4, 150)));
    m.on_message(message(k_utc0 + 4, after(4, 160))); // duplicate (e.g. RMC + ZDA)
    m.on_pulse(pulse(5));
    m.on_message(message(k_utc0 + 5, after(5, 150)));
    m.on_message(message(k_utc0 + 7, after(5, 160))); // conflicting label
    m.service(after(6, 0));
    const auto out = drain(m);
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].kind, label_kind::paired);
    EXPECT_EQ(out[1].kind, label_kind::unlabelled);
    EXPECT_EQ(m.statistics().duplicate_messages, 1U);
    EXPECT_EQ(m.statistics().conflicting_messages, 1U);

    // Window nearly a full period wide: a message between two close pulses is ambiguous.
    matcher_config wide;
    wide.max_delay = nanoseconds{999 * k_ms};
    pulse_matcher a(wide);
    a.on_pulse(pulse(0));
    a.on_pulse(pps_pulse{after(0, 2), 1, 1, 0, nanoseconds{0}});
    a.on_message(message(k_utc0, after(0, 500)));
    EXPECT_EQ(a.statistics().ambiguous, 1U);
}

TEST(pulse_matcher, new_generation_restarts_confirmation)
{
    pulse_matcher m(matcher_config{});
    (void)run(m, 0, 5, 150);
    EXPECT_EQ(m.state(), association_state::confirmed);
    // PPS engine re-anchored: index restarts at 0 for pulse "5".
    for (int64_t k = 5; k < 9; ++k)
    {
        m.on_pulse(pps_pulse{pulse_time(k), static_cast<uint64_t>(k - 5), 2, 0, nanoseconds{0}});
        m.on_message(message(k_utc0 + k, after(k, 150)));
    }
    m.service(after(9, 0));
    const auto out = drain(m);
    ASSERT_EQ(out.size(), 4U);
    EXPECT_EQ(out[0].kind, label_kind::unlabelled);
    EXPECT_EQ(out[1].kind, label_kind::unlabelled);
    EXPECT_EQ(out[2].kind, label_kind::paired);
    EXPECT_EQ(label_s(out[2]), k_utc0 + 7);
    EXPECT_EQ(m.statistics().wrong_second, 0U);
}

TEST(pulse_matcher, bounded_queues_and_validation)
{
    pulse_matcher m(matcher_config{});
    for (int64_t k = 0; k < 20; ++k)
    {
        m.on_pulse(pulse(k));
        m.on_message(message(k_utc0 + k, after(k, 150)));
    }
    m.service(after(21, 0));
    EXPECT_EQ(drain(m).size(), pulse_matcher::k_output_capacity);
    EXPECT_EQ(m.statistics().dropped, 20U - pulse_matcher::k_output_capacity);
    // Many messages with no pulses stay bounded.
    for (int64_t k = 0; k < 50; ++k)
    {
        m.on_message(message(k_utc0 + k, monotonic_time{nanoseconds{k}}));
    }

    matcher_config bad;
    bad.max_delay = nanoseconds{k_s};
    EXPECT_EQ(pulse_matcher::validate(bad), errc::invalid_argument);
    bad = matcher_config{};
    bad.min_delay = nanoseconds{-1};
    EXPECT_EQ(pulse_matcher::validate(bad), errc::invalid_argument);
    bad = matcher_config{};
    bad.confirm_count = 0;
    EXPECT_EQ(pulse_matcher::validate(bad), errc::invalid_argument);
    pulse_matcher invalid(bad);
    EXPECT_EQ(invalid.config_status(), errc::invalid_argument);
    invalid.on_pulse(pulse(0));
    labelled_pulse p;
    EXPECT_FALSE(invalid.pop(p));
    m.reset();
    EXPECT_EQ(m.state(), association_state::none);
    EXPECT_FALSE(m.pop(p));
}

} // namespace
} // namespace chronos::gnss
