// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sync/observation.hpp"
#include "chronos/sync/transport.hpp"

#include <gtest/gtest.h>

#include <array>

namespace chronos::sync
{
namespace
{

class recording_observer final : public transport_observer
{
public:
    void on_transport_state(transport_state) noexcept override
    {
        ++calls;
    }
    void on_receive(const endpoint&, std::span<const uint8_t>,
                    const transport_timestamp&) noexcept override
    {
        ++calls;
    }
    void on_tx_complete(uint32_t, errc, const transport_timestamp&) noexcept override
    {
        ++calls;
    }
    int calls{0};
};

TEST(null_transport, fails_fast_and_never_reports_success)
{
    null_transport t;
    recording_observer a;
    recording_observer b;
    EXPECT_EQ(t.state(), transport_state::unavailable);
    EXPECT_EQ(t.attach(a), errc::ok);
    EXPECT_EQ(t.attach(b), errc::busy);
    const std::array<uint8_t, 48> payload{};
    tx_request req;
    req.destination = endpoint::ipv4(192, 0, 2, 1, 123);
    req.payload = payload;
    for (int i = 0; i < 1000; ++i)
    {
        ASSERT_EQ(t.send(req), errc::unavailable);
    }
    EXPECT_EQ(t.cancel(1), errc::not_found);
    t.detach();
    EXPECT_EQ(t.attach(b), errc::ok);
    EXPECT_EQ(a.calls + b.calls, 0);
    EXPECT_EQ(t.caps().max_payload, 0U);
}

TEST(observation, total_error_saturates)
{
    time_observation o;
    o.uncertainty = nanoseconds{5};
    o.root_error = nanoseconds{7};
    EXPECT_EQ(o.total_error(), nanoseconds{12});
    o.root_error = nanoseconds::max();
    EXPECT_EQ(o.total_error(), nanoseconds::max());
}

TEST(observation, unknown_error_is_absorbing)
{
    static_assert(k_unknown_error == nanoseconds::max());
    static_assert(k_unknown_error == clock_quality{}.max_error);
    time_observation o;
    o.uncertainty = nanoseconds{1};
    o.root_error = k_unknown_error;
    EXPECT_EQ(o.total_error(), k_unknown_error);
    o.uncertainty = k_unknown_error;
    o.root_error = nanoseconds{1};
    EXPECT_EQ(o.total_error(), k_unknown_error);
}

TEST(endpoint, ipv4_helper)
{
    const endpoint e = endpoint::ipv4(10, 1, 2, 3, 123);
    EXPECT_EQ(e.fam, endpoint::family::ipv4);
    EXPECT_EQ(e.address[3], 3U);
    EXPECT_EQ(e.port, 123U);
    EXPECT_NE(e, endpoint{});
}

} // namespace
} // namespace chronos::sync
