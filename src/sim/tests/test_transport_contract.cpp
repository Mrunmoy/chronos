// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/testing/transport_contract.hpp"

#include "chronos/sim/clocks.hpp"
#include "chronos/sim/engine.hpp"
#include "chronos/sim/network.hpp"
#include "chronos/sim/oscillator.hpp"
#include "chronos/sim/sim_transport.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

/// sim_transport between two nodes; @p Timestamps selects none / software / hardware stamps.
template <int Timestamps>
struct sim_harness
{
    static constexpr bool k_can_be_available = true;
    static constexpr bool k_can_hold_tx = true;

    sim_harness()
        : net(eng, 1234)
        , a(net.add_node("a"))
        , b(net.add_node("b"))
        , osc(osc_config())
        , clock(eng, osc)
    {
        link_config link;
        link.delay = 50us;
        net.connect_symmetric(a, b, link);
        sim_transport_config ca;
        ca.local = sync::endpoint::ipv4(10, 0, 0, 1, 123);
        ca.tx_queue_capacity = 4;
        if (Timestamps == 1)
        {
            ca.software_clock = &clock;
            ca.sw_rx_latency = 3us;
            ca.sw_tx_latency = 2us;
        }
        if (Timestamps == 2)
        {
            ca.hardware_clock = &clock;
            ca.hw_quantum = 8ns;
        }
        sim_transport_config cb;
        cb.local = sync::endpoint::ipv4(10, 0, 0, 2, 123);
        under_test = std::make_unique<sim_transport>(eng, net, a, ca);
        peer_transport = std::make_unique<sim_transport>(eng, net, b, cb);
        sink.on_rx = [this](const sync::endpoint&, std::span<const uint8_t> p,
                            const sync::transport_timestamp&) { got.emplace_back(p.begin(), p.end()); };
        (void)peer_transport->attach(sink);
    }

    static oscillator_config osc_config()
    {
        oscillator_config c;
        c.nominal_hz = 125'000'000;
        c.offset_ppm = 3.0;
        return c;
    }

    sync::datagram_transport& transport()
    {
        return *under_test;
    }
    bool set_available(bool up)
    {
        under_test->set_state(up ? sync::transport_state::available
                                 : sync::transport_state::unavailable);
        return true;
    }
    void hold_tx(bool hold)
    {
        under_test->hold_tx(hold);
    }
    void pump()
    {
        eng.run_all(1'000'000);
    }
    sync::endpoint peer()
    {
        return peer_transport->local();
    }
    std::vector<std::vector<uint8_t>> peer_received()
    {
        return got;
    }
    bool send_from_peer(std::span<const uint8_t> payload)
    {
        sync::tx_request r;
        r.destination = under_test->local();
        r.payload = payload;
        return peer_transport->send(r) == errc::ok;
    }

    engine eng;
    network net;
    node_id a;
    node_id b;
    oscillator osc;
    oscillator_clock clock;
    std::unique_ptr<sim_transport> under_test;
    std::unique_ptr<sim_transport> peer_transport;
    callback_observer sink;
    std::vector<std::vector<uint8_t>> got;
};

struct null_harness
{
    static constexpr bool k_can_be_available = false;
    static constexpr bool k_can_hold_tx = false;

    sync::datagram_transport& transport()
    {
        return t;
    }
    bool set_available(bool up)
    {
        return !up;
    }
    void hold_tx(bool)
    {
    }
    void pump()
    {
    }
    sync::endpoint peer()
    {
        return sync::endpoint::ipv4(192, 0, 2, 1, 123);
    }
    std::vector<std::vector<uint8_t>> peer_received()
    {
        return {};
    }
    bool send_from_peer(std::span<const uint8_t>)
    {
        return false;
    }

    sync::null_transport t;
};

} // namespace
} // namespace chronos::sim

namespace chronos::sim::testing
{
namespace
{

using harnesses = ::testing::Types<sim_harness<0>, sim_harness<1>, sim_harness<2>, null_harness>;
INSTANTIATE_TYPED_TEST_SUITE_P(sim_and_null, datagram_transport_contract, harnesses);

} // namespace
} // namespace chronos::sim::testing
