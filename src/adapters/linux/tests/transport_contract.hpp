// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file transport_contract.hpp
/// @brief Adapter-independent checks of the sync::datagram_transport contract.
///
/// A harness supplies the transport under test, a pump() that runs its event processing once
/// (bounded, may block briefly) and a reachable destination. Intended to be unified with the
/// simulator's transport contract suite.

#pragma once

#include "chronos/sync/transport.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>

namespace chronos::test::transport_contract
{

struct harness
{
    sync::datagram_transport& transport;
    std::function<void()> pump;
    sync::endpoint destination;
};

class counting_observer : public sync::transport_observer
{
public:
    virtual ~counting_observer() = default;

    void on_transport_state(sync::transport_state s) noexcept override
    {
        last_state = s;
        ++state_calls;
    }
    void on_receive(const sync::endpoint&, std::span<const uint8_t>,
                    const sync::transport_timestamp&) noexcept override
    {
        ++receives;
    }
    void on_tx_complete(uint32_t token, errc status, const sync::transport_timestamp&) noexcept override
    {
        ++completions[token];
        statuses[token] = status;
        ++total_completions;
        if (detach_after_first && transport != nullptr)
        {
            transport->detach();
        }
    }

    sync::transport_state last_state{sync::transport_state::unavailable};
    int state_calls{0};
    int receives{0};
    int total_completions{0};
    std::map<uint32_t, int> completions;
    std::map<uint32_t, errc> statuses;
    bool detach_after_first{false};
    sync::datagram_transport* transport{nullptr};
};

inline sync::tx_request request(const harness& h, std::span<const uint8_t> payload, uint32_t token)
{
    sync::tx_request r;
    r.destination = h.destination;
    r.payload = payload;
    r.token = token;
    return r;
}

/// Pump until @p done or @p max_pumps iterations.
template <typename Pred>
void pump_until(const harness& h, Pred done, int max_pumps = 200)
{
    for (int i = 0; i < max_pumps && !done(); ++i)
    {
        h.pump();
    }
}

inline void requires_an_observer(const harness& h)
{
    const std::array<uint8_t, 8> p{};
    EXPECT_EQ(h.transport.send(request(h, p, 1)), errc::invalid_state);
}

inline void single_observer(const harness& h)
{
    counting_observer a;
    counting_observer b;
    ASSERT_EQ(h.transport.attach(a), errc::ok);
    EXPECT_EQ(h.transport.attach(a), errc::ok);
    EXPECT_EQ(h.transport.attach(b), errc::busy);
    h.transport.detach();
    h.transport.detach(); // idempotent
    EXPECT_EQ(h.transport.attach(b), errc::ok);
    h.transport.detach();
}

inline void exactly_once_completion(const harness& h)
{
    counting_observer o;
    ASSERT_EQ(h.transport.attach(o), errc::ok);
    const std::array<uint8_t, 48> p{1, 2, 3};
    int accepted = 0;
    for (uint32_t token = 100; token < 140; ++token)
    {
        const errc e = h.transport.send(request(h, p, token));
        if (e == errc::ok)
        {
            ++accepted;
        }
        else
        {
            EXPECT_EQ(e, errc::would_block);
            h.pump();
        }
    }
    pump_until(h, [&] { return o.total_completions == accepted; });
    h.pump();
    EXPECT_EQ(o.total_completions, accepted);
    for (const auto& [token, n] : o.completions)
    {
        EXPECT_EQ(n, 1) << "token " << token;
    }
    h.transport.detach();
}

inline void bounded_queue(const harness& h)
{
    counting_observer o;
    ASSERT_EQ(h.transport.attach(o), errc::ok);
    const std::array<uint8_t, 16> p{};
    int accepted = 0;
    errc last = errc::ok;
    for (uint32_t token = 0; token < 10'000 && last == errc::ok; ++token)
    {
        last = h.transport.send(request(h, p, token));
        accepted += (last == errc::ok) ? 1 : 0;
    }
    EXPECT_EQ(last, errc::would_block) << "queue never filled";
    EXPECT_LT(accepted, 10'000);
    pump_until(h, [&] { return o.total_completions == accepted; });
    EXPECT_EQ(o.total_completions, accepted);
    h.transport.detach();
}

inline void cancellation_is_exactly_once(const harness& h)
{
    counting_observer o;
    ASSERT_EQ(h.transport.attach(o), errc::ok);
    const std::array<uint8_t, 16> p{};
    ASSERT_EQ(h.transport.send(request(h, p, 7)), errc::ok);
    const errc c = h.transport.cancel(7);
    EXPECT_TRUE(c == errc::ok || c == errc::not_found);
    EXPECT_EQ(h.transport.cancel(7), errc::not_found);
    EXPECT_EQ(h.transport.cancel(9999), errc::not_found);
    pump_until(h, [&] { return o.total_completions == 1; });
    h.pump();
    EXPECT_EQ(o.completions[7], 1);
    if (c == errc::ok)
    {
        EXPECT_EQ(o.statuses[7], errc::cancelled);
    }
    EXPECT_EQ(h.transport.cancel(7), errc::not_found);
    h.transport.detach();
}

inline void detach_from_callback_stops_callbacks(const harness& h)
{
    counting_observer o;
    o.detach_after_first = true;
    o.transport = &h.transport;
    ASSERT_EQ(h.transport.attach(o), errc::ok);
    const std::array<uint8_t, 16> p{};
    ASSERT_EQ(h.transport.send(request(h, p, 1)), errc::ok);
    ASSERT_EQ(h.transport.send(request(h, p, 2)), errc::ok);
    pump_until(h, [&] { return o.total_completions >= 1; });
    for (int i = 0; i < 5; ++i)
    {
        h.pump();
    }
    EXPECT_EQ(o.total_completions, 1);
    h.transport.detach();
}

inline void rejects_oversized_payload(const harness& h)
{
    counting_observer o;
    ASSERT_EQ(h.transport.attach(o), errc::ok);
    const size_t too_big = static_cast<size_t>(h.transport.caps().max_payload) + 1U;
    std::array<uint8_t, 65536> p{};
    EXPECT_EQ(h.transport.send(request(h, std::span<const uint8_t>(p.data(), too_big), 1)),
              errc::invalid_argument);
    h.pump();
    EXPECT_EQ(o.total_completions, 0);
    h.transport.detach();
}

/// Run every check in sequence against one harness.
inline void run_all(const harness& h)
{
    requires_an_observer(h);
    single_observer(h);
    exactly_once_completion(h);
    bounded_queue(h);
    cancellation_is_exactly_once(h);
    detach_from_callback_stops_callbacks(h);
    rejects_oversized_payload(h);
}

} // namespace chronos::test::transport_contract
