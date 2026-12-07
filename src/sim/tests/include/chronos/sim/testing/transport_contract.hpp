// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file transport_contract.hpp
/// @brief Reusable GoogleTest suite checking any sync::datagram_transport against the contract
///        in chronos/sync/transport.hpp.
///
/// Usage (link chronos::sim_transport_contract):
/// @code
///   struct my_harness { ... see below ... };
///   using my_types = ::testing::Types<my_harness>;
///   INSTANTIATE_TYPED_TEST_SUITE_P(my_transport, datagram_transport_contract, my_types);
/// @endcode
///
/// A harness H is default-constructible (a fresh transport per test) and provides:
/// @code
///   static constexpr bool k_can_be_available;  // false for transports that never carry data
///   static constexpr bool k_can_hold_tx;       // hold_tx() supported
///   sync::datagram_transport& transport();
///   bool set_available(bool available);  // drive link state; false if not supported
///   void hold_tx(bool hold);             // keep accepted requests queued (if k_can_hold_tx)
///   void pump();                         // run all pending asynchronous work to quiescence
///   sync::endpoint peer();               // reachable destination
///   std::vector<std::vector<uint8_t>> peer_received();  // payloads delivered to peer()
///   bool send_from_peer(std::span<const uint8_t> payload);  // peer -> transport under test
/// @endcode
/// pump() must be bounded and must not block on a real clock longer than the transport needs.
/// Tests needing availability or hold support are skipped when the harness lacks them.

#pragma once

#include "chronos/core/error.hpp"
#include "chronos/sync/transport.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace chronos::sim::testing
{

/// @brief Observer that records every callback and checks per-observer invariants.
class contract_observer final : public sync::transport_observer
{
public:
    struct completion
    {
        errc status;
        sync::transport_timestamp ts;
    };

    void on_transport_state(sync::transport_state state) noexcept override
    {
        enter();
        states.push_back(state);
        leave();
    }
    void on_receive(const sync::endpoint& source, std::span<const uint8_t> payload,
                    const sync::transport_timestamp& rx_time) noexcept override
    {
        enter();
        sources.push_back(source);
        received.emplace_back(payload.begin(), payload.end());
        rx_times.push_back(rx_time);
        leave();
    }
    void on_tx_complete(uint32_t token, errc status,
                        const sync::transport_timestamp& tx_time) noexcept override
    {
        enter();
        completions[token].push_back({status, tx_time});
        ++completion_count;
        leave();
    }

    [[nodiscard]] std::size_t calls() const noexcept
    {
        return states.size() + received.size() + completion_count;
    }

    std::vector<sync::transport_state> states;
    std::vector<sync::endpoint> sources;
    std::vector<std::vector<uint8_t>> received;
    std::vector<sync::transport_timestamp> rx_times;
    std::map<uint32_t, std::vector<completion>> completions;
    std::size_t completion_count{0};
    bool reentered{false};

private:
    void enter() noexcept
    {
        reentered = reentered || m_inside;
        m_inside = true;
    }
    void leave() noexcept
    {
        m_inside = false;
    }
    bool m_inside{false};
};

template <typename Harness>
class datagram_transport_contract : public ::testing::Test
{
protected:
    static constexpr std::size_t k_queue_probe_limit = 65'536;

    [[nodiscard]] sync::tx_request request_to_peer(std::span<const uint8_t> payload,
                                                   uint32_t token, bool want_ts = false)
    {
        sync::tx_request r;
        r.destination = h.peer();
        r.payload = payload;
        r.token = token;
        r.want_tx_timestamp = want_ts;
        return r;
    }

    [[nodiscard]] bool make_available()
    {
        if (!Harness::k_can_be_available || !h.set_available(true))
        {
            return false;
        }
        h.pump();
        return true;
    }

    Harness h;
};

// GTEST_SKIP() must run in the test body itself, hence a macro.
#define CHRONOS_CONTRACT_REQUIRE_AVAILABLE()                                                       \
    if (!this->make_available())                                                                   \
    {                                                                                              \
        GTEST_SKIP() << "transport cannot be made available";                                     \
    }

TYPED_TEST_SUITE_P(datagram_transport_contract);

TYPED_TEST_P(datagram_transport_contract, caps_are_consistent_with_availability)
{
    const sync::transport_caps c = this->h.transport().caps();
    if (TypeParam::k_can_be_available)
    {
        EXPECT_GT(c.max_payload, 0U);
    }
    else
    {
        EXPECT_NE(this->h.transport().state(), sync::transport_state::available);
    }
}

TYPED_TEST_P(datagram_transport_contract, attach_is_exclusive_and_detach_is_idempotent)
{
    auto& t = this->h.transport();
    contract_observer a;
    contract_observer b;
    ASSERT_EQ(t.attach(a), errc::ok);
    EXPECT_EQ(t.attach(b), errc::busy);
    t.detach();
    t.detach();
    EXPECT_EQ(t.attach(b), errc::ok);
    t.detach();
    EXPECT_EQ(t.attach(a), errc::ok);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, send_without_observer_is_refused)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    const std::array<uint8_t, 4> payload{1, 2, 3, 4};
    const errc e = this->h.transport().send(this->request_to_peer(payload, 1));
    EXPECT_NE(e, errc::ok);
    this->h.pump();
    EXPECT_TRUE(this->h.peer_received().empty());
}

TYPED_TEST_P(datagram_transport_contract, unavailable_send_fails_fast_and_never_completes)
{
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    if (TypeParam::k_can_be_available && !this->h.set_available(false))
    {
        t.detach();
        GTEST_SKIP() << "transport cannot be made unavailable";
    }
    this->h.pump();
    ASSERT_NE(t.state(), sync::transport_state::available);
    const std::array<uint8_t, 8> payload{};
    for (uint32_t i = 0; i < 1000; ++i)
    {
        ASSERT_EQ(t.send(this->request_to_peer(payload, i)), errc::unavailable);
    }
    this->h.pump();
    EXPECT_EQ(o.completion_count, 0U);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, accepted_send_completes_exactly_once)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    const std::array<uint8_t, 16> payload{9, 8, 7};
    std::vector<uint32_t> accepted;
    for (uint32_t token = 100; token < 104; ++token)
    {
        const errc e = t.send(this->request_to_peer(payload, token));
        ASSERT_TRUE(e == errc::ok || e == errc::would_block) << static_cast<int>(e);
        if (e == errc::ok)
        {
            accepted.push_back(token);
        }
        this->h.pump();
    }
    ASSERT_FALSE(accepted.empty());
    for (uint32_t token : accepted)
    {
        ASSERT_EQ(o.completions[token].size(), 1U) << token;
        EXPECT_EQ(o.completions[token][0].status, errc::ok);
    }
    EXPECT_EQ(o.completion_count, accepted.size());
    EXPECT_EQ(this->h.peer_received().size(), accepted.size());
    EXPECT_FALSE(o.reentered);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, payload_is_copied_on_send)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    std::vector<uint8_t> buffer{0xAA, 0xBB, 0xCC, 0xDD};
    ASSERT_EQ(t.send(this->request_to_peer(buffer, 7)), errc::ok);
    std::fill(buffer.begin(), buffer.end(), uint8_t{0});
    buffer.clear();
    buffer.shrink_to_fit();
    this->h.pump();
    const auto got = this->h.peer_received();
    ASSERT_EQ(got.size(), 1U);
    EXPECT_EQ(got[0], (std::vector<uint8_t>{0xAA, 0xBB, 0xCC, 0xDD}));
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, invalid_requests_are_rejected_without_completion)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    const uint16_t max = t.caps().max_payload;
    std::vector<uint8_t> big(static_cast<std::size_t>(max) + 1U, 0x55);
    EXPECT_EQ(t.send(this->request_to_peer(big, 1)), errc::invalid_argument);
    sync::tx_request no_destination;
    no_destination.payload = std::span<const uint8_t>(big.data(), 1);
    no_destination.token = 2;
    EXPECT_EQ(t.send(no_destination), errc::invalid_argument);
    this->h.pump();
    EXPECT_EQ(o.completion_count, 0U);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, queue_is_bounded_and_never_overcompletes)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    if (TypeParam::k_can_hold_tx)
    {
        this->h.hold_tx(true);
    }
    const std::array<uint8_t, 32> payload{};
    std::size_t accepted = 0;
    bool blocked = false;
    for (uint32_t token = 0; token < this->k_queue_probe_limit; ++token)
    {
        const errc e = t.send(this->request_to_peer(payload, token));
        if (e == errc::would_block)
        {
            blocked = true;
            break;
        }
        ASSERT_EQ(e, errc::ok);
        ++accepted;
    }
    EXPECT_TRUE(blocked) << "no would_block after " << accepted << " sends";
    if (TypeParam::k_can_hold_tx)
    {
        this->h.hold_tx(false);
    }
    this->h.pump();
    EXPECT_EQ(o.completion_count, accepted);
    for (const auto& [token, list] : o.completions)
    {
        EXPECT_EQ(list.size(), 1U) << token;
    }
    // Space is available again once completions were delivered.
    EXPECT_EQ(t.send(this->request_to_peer(payload, 1'000'000)), errc::ok);
    this->h.pump();
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, cancel_unknown_token_is_not_found)
{
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    EXPECT_EQ(t.cancel(0xDEAD), errc::not_found);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, cancel_queued_request_completes_cancelled_once)
{
    if (!TypeParam::k_can_hold_tx)
    {
        GTEST_SKIP() << "harness cannot hold transmissions";
    }
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    this->h.hold_tx(true);
    const std::array<uint8_t, 4> payload{1, 1, 1, 1};
    ASSERT_EQ(t.send(this->request_to_peer(payload, 41)), errc::ok);
    ASSERT_EQ(t.send(this->request_to_peer(payload, 42)), errc::ok);
    EXPECT_EQ(t.cancel(41), errc::ok);
    EXPECT_EQ(t.cancel(41), errc::not_found);
    this->h.hold_tx(false);
    this->h.pump();
    ASSERT_EQ(o.completions[41].size(), 1U);
    EXPECT_EQ(o.completions[41][0].status, errc::cancelled);
    ASSERT_EQ(o.completions[42].size(), 1U);
    EXPECT_EQ(o.completions[42][0].status, errc::ok);
    EXPECT_EQ(this->h.peer_received().size(), 1U);
    EXPECT_EQ(t.cancel(42), errc::not_found);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, losing_the_link_never_reports_queued_requests_as_sent)
{
    if (!TypeParam::k_can_hold_tx)
    {
        GTEST_SKIP() << "harness cannot hold transmissions";
    }
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    this->h.hold_tx(true);
    const std::array<uint8_t, 4> payload{};
    ASSERT_EQ(t.send(this->request_to_peer(payload, 5)), errc::ok);
    ASSERT_EQ(t.send(this->request_to_peer(payload, 6)), errc::ok);
    ASSERT_TRUE(this->h.set_available(false));
    this->h.hold_tx(false);
    this->h.pump();
    for (uint32_t token : {5U, 6U})
    {
        ASSERT_EQ(o.completions[token].size(), 1U);
        EXPECT_NE(o.completions[token][0].status, errc::ok);
    }
    EXPECT_TRUE(this->h.peer_received().empty());
    ASSERT_FALSE(o.states.empty());
    EXPECT_NE(o.states.back(), sync::transport_state::available);
    ASSERT_TRUE(this->h.set_available(true));
    this->h.pump();
    EXPECT_EQ(o.states.back(), sync::transport_state::available);
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, no_callbacks_after_detach)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    const std::array<uint8_t, 4> payload{3, 3, 3, 3};
    ASSERT_EQ(t.send(this->request_to_peer(payload, 1)), errc::ok);
    (void)this->h.send_from_peer(payload);
    t.detach();
    const std::size_t before = o.calls();
    this->h.pump();
    (void)this->h.send_from_peer(payload);
    this->h.pump();
    EXPECT_EQ(o.calls(), before);
}

TYPED_TEST_P(datagram_transport_contract, observer_may_be_destroyed_after_detach)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    auto o = std::make_unique<contract_observer>();
    ASSERT_EQ(t.attach(*o), errc::ok);
    const std::array<uint8_t, 4> payload{4, 4, 4, 4};
    for (uint32_t token = 0; token < 3; ++token)
    {
        (void)t.send(this->request_to_peer(payload, token));
    }
    (void)this->h.send_from_peer(payload);
    t.detach();
    o.reset(); // sanitizers flag any later callback into the freed observer
    this->h.pump();
    (void)this->h.send_from_peer(payload);
    this->h.pump();
    contract_observer fresh;
    ASSERT_EQ(t.attach(fresh), errc::ok);
    this->h.pump();
    EXPECT_TRUE(fresh.completions.empty()) << "completions of the old observer leaked";
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, receive_delivers_payload_and_honours_timestamp_caps)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    const std::array<uint8_t, 5> payload{'c', 'h', 'r', 'o', 'n'};
    if (!this->h.send_from_peer(payload))
    {
        t.detach();
        GTEST_SKIP() << "harness cannot inject traffic";
    }
    this->h.pump();
    ASSERT_EQ(o.received.size(), 1U);
    EXPECT_EQ(o.received[0], std::vector<uint8_t>(payload.begin(), payload.end()));
    const sync::transport_caps c = t.caps();
    const sync::transport_timestamp& ts = o.rx_times[0];
    if (ts.kind == sync::timestamp_kind::hardware)
    {
        EXPECT_TRUE(c.hardware_rx_timestamps);
    }
    else if (ts.kind == sync::timestamp_kind::software)
    {
        EXPECT_TRUE(c.software_rx_timestamps);
    }
    else
    {
        EXPECT_FALSE(c.hardware_rx_timestamps || c.software_rx_timestamps);
    }
    t.detach();
}

TYPED_TEST_P(datagram_transport_contract, tx_timestamp_only_when_requested_and_supported)
{
    CHRONOS_CONTRACT_REQUIRE_AVAILABLE();
    auto& t = this->h.transport();
    contract_observer o;
    ASSERT_EQ(t.attach(o), errc::ok);
    const std::array<uint8_t, 4> payload{};
    ASSERT_EQ(t.send(this->request_to_peer(payload, 1, false)), errc::ok);
    this->h.pump();
    ASSERT_EQ(t.send(this->request_to_peer(payload, 2, true)), errc::ok);
    this->h.pump();
    ASSERT_EQ(o.completions[1].size(), 1U);
    ASSERT_EQ(o.completions[2].size(), 1U);
    const sync::transport_caps c = t.caps();
    const bool can = c.hardware_tx_timestamps || c.software_tx_timestamps;
    EXPECT_EQ(o.completions[2][0].ts.valid(), can);
    for (const auto* ts : {&o.completions[1][0].ts, &o.completions[2][0].ts})
    {
        if (ts->kind == sync::timestamp_kind::hardware)
        {
            EXPECT_TRUE(c.hardware_tx_timestamps);
        }
        if (ts->kind == sync::timestamp_kind::software)
        {
            EXPECT_TRUE(c.software_tx_timestamps);
        }
    }
    t.detach();
}

REGISTER_TYPED_TEST_SUITE_P(datagram_transport_contract, caps_are_consistent_with_availability,
                            attach_is_exclusive_and_detach_is_idempotent,
                            send_without_observer_is_refused,
                            unavailable_send_fails_fast_and_never_completes,
                            accepted_send_completes_exactly_once, payload_is_copied_on_send,
                            invalid_requests_are_rejected_without_completion,
                            queue_is_bounded_and_never_overcompletes,
                            cancel_unknown_token_is_not_found,
                            cancel_queued_request_completes_cancelled_once,
                            losing_the_link_never_reports_queued_requests_as_sent,
                            no_callbacks_after_detach, observer_may_be_destroyed_after_detach,
                            receive_delivers_payload_and_honours_timestamp_caps,
                            tx_timestamp_only_when_requested_and_supported);

} // namespace chronos::sim::testing

#undef CHRONOS_CONTRACT_REQUIRE_AVAILABLE
