// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

#include "chronos/sim/sim_transport.hpp"

#include "chronos/sim/clocks.hpp"
#include "chronos/sim/oscillator.hpp"

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <vector>

namespace chronos::sim
{
namespace
{

using namespace std::chrono_literals;

struct rx_record
{
    sync::endpoint source;
    std::vector<uint8_t> payload;
    sync::transport_timestamp ts;
    true_time at;
};

struct tx_record
{
    uint32_t token;
    errc status;
    sync::transport_timestamp ts;
    true_time at;
};

struct bench
{
    bench()
        : net(eng, 5)
        , client_node(net.add_node("client"))
        , server_node(net.add_node("server"))
        , client_osc(osc(25.0))
        , client_clock(eng, client_osc)
        , server_clock(eng)
    {
        link_config l;
        l.delay = 100us;
        net.connect_symmetric(client_node, server_node, l, 10us);
    }

    static oscillator_config osc(double ppm)
    {
        oscillator_config c;
        c.nominal_hz = 125'000'000; // 8 ns ticks
        c.offset_ppm = ppm;
        return c;
    }

    void observe(sim_transport& t, callback_observer& o, std::vector<rx_record>& rx,
                 std::vector<tx_record>& tx)
    {
        o.on_rx = [this, &rx](const sync::endpoint& s, std::span<const uint8_t> p,
                              const sync::transport_timestamp& ts) {
            rx.push_back({s, std::vector<uint8_t>(p.begin(), p.end()), ts, eng.now()});
        };
        o.on_tx = [this, &tx](uint32_t token, errc st, const sync::transport_timestamp& ts) {
            tx.push_back({token, st, ts, eng.now()});
        };
        ASSERT_EQ(t.attach(o), errc::ok);
    }

    engine eng;
    network net;
    node_id client_node;
    node_id server_node;
    oscillator client_osc;
    oscillator_clock client_clock;
    reference_clock server_clock;
    sync::endpoint client_ep = sync::endpoint::ipv4(192, 168, 1, 10, 5000);
    sync::endpoint server_ep = sync::endpoint::ipv4(192, 168, 1, 1, 123);
};

TEST(sim_transport, hardware_timestamps_are_taken_at_wire_time)
{
    bench b;
    sim_transport_config cc;
    cc.local = b.client_ep;
    cc.hardware_clock = &b.client_clock;
    cc.hw_quantum = 8ns;
    cc.tx_service_time = 2us;
    sim_transport client{b.eng, b.net, b.client_node, cc};
    sim_transport_config sc;
    sc.local = b.server_ep;
    sc.hardware_clock = &b.server_clock;
    sim_transport server{b.eng, b.net, b.server_node, sc};

    callback_observer co;
    callback_observer so;
    std::vector<rx_record> crx;
    std::vector<rx_record> srx;
    std::vector<tx_record> ctx;
    std::vector<tx_record> stx;
    b.observe(client, co, crx, ctx);
    b.observe(server, so, srx, stx);
    // Server hook: echo every request back to its sender.
    so.on_rx = [&](const sync::endpoint& src, std::span<const uint8_t> p,
                   const sync::transport_timestamp& ts) {
        srx.push_back({src, std::vector<uint8_t>(p.begin(), p.end()), ts, b.eng.now()});
        sync::tx_request reply;
        reply.destination = src;
        reply.payload = p;
        reply.token = 900;
        reply.want_tx_timestamp = true;
        EXPECT_EQ(server.send(reply), errc::ok);
    };

    b.eng.run_for(1ms);
    const std::array<uint8_t, 48> request{0x23};
    sync::tx_request r;
    r.destination = b.server_ep;
    r.payload = request;
    r.token = 1;
    r.want_tx_timestamp = true;
    ASSERT_EQ(client.send(r), errc::ok);
    b.eng.run_all(1000);

    const true_time t1 = true_time{1ms + 2us};    // client departure
    const true_time t2 = t1 + 105us;              // server arrival (asymmetric +5 us)
    const true_time t3 = t2 + 1us;                // server departure (default service time)
    const true_time t4 = t3 + 95us;               // client arrival
    ASSERT_EQ(ctx.size(), 1U);
    EXPECT_EQ(ctx[0].ts.kind, sync::timestamp_kind::hardware);
    EXPECT_EQ(ctx[0].ts.value.count() % 8, 0);
    EXPECT_EQ(ctx[0].ts.value, b.client_clock.stamp_at(t1) - b.client_clock.stamp_at(t1) % 8);
    EXPECT_EQ(ctx[0].ts.uncertainty, 8ns);
    ASSERT_EQ(srx.size(), 1U);
    EXPECT_EQ(srx[0].at, t2);
    EXPECT_EQ(srx[0].ts.value, b.server_clock.stamp_at(t2));
    EXPECT_EQ(srx[0].source, b.client_ep);
    ASSERT_EQ(stx.size(), 1U);
    EXPECT_EQ(stx[0].ts.value, b.server_clock.stamp_at(t3));
    ASSERT_EQ(crx.size(), 1U);
    EXPECT_EQ(crx[0].at, t4);
    EXPECT_EQ(crx[0].payload, std::vector<uint8_t>(request.begin(), request.end()));
    EXPECT_EQ(crx[0].ts.value, b.client_clock.stamp_at(t4) - b.client_clock.stamp_at(t4) % 8);
    client.detach();
    server.detach();
}

TEST(sim_transport, software_timestamps_include_stack_latency_and_quantum)
{
    bench b;
    sim_transport_config cc;
    cc.local = b.client_ep;
    cc.software_clock = &b.client_clock;
    cc.sw_rx_latency = 7us;
    cc.sw_tx_latency = 3us;
    cc.sw_quantum = 1us;
    sim_transport client{b.eng, b.net, b.client_node, cc};
    sim_transport_config sc;
    sc.local = b.server_ep;
    sim_transport server{b.eng, b.net, b.server_node, sc};
    callback_observer co;
    callback_observer so;
    std::vector<rx_record> crx;
    std::vector<rx_record> srx;
    std::vector<tx_record> ctx;
    std::vector<tx_record> stx;
    b.observe(client, co, crx, ctx);
    b.observe(server, so, srx, stx);

    const std::array<uint8_t, 4> p{1, 2, 3, 4};
    sync::tx_request r{b.server_ep, p, 5, true};
    ASSERT_EQ(client.send(r), errc::ok);
    sync::tx_request back{b.client_ep, p, 6, false};
    b.eng.run_all(1000);
    ASSERT_EQ(server.send(back), errc::ok);
    const true_time sent_back = b.eng.now() + 1us;
    b.eng.run_all(1000);

    ASSERT_EQ(ctx.size(), 1U);
    EXPECT_EQ(ctx[0].at, true_time{1us + 3us});
    EXPECT_EQ(ctx[0].ts.kind, sync::timestamp_kind::software);
    EXPECT_EQ(ctx[0].ts.value, nanoseconds{b.client_osc.nominal_ns_at(ctx[0].at)} / 1000 * 1000);
    EXPECT_EQ(ctx[0].ts.uncertainty, 1us);
    ASSERT_EQ(crx.size(), 1U);
    EXPECT_EQ(crx[0].at, sent_back + 95us + 7us);
    EXPECT_EQ(crx[0].ts.kind, sync::timestamp_kind::software);
    EXPECT_FALSE(srx.empty());
    EXPECT_FALSE(srx[0].ts.valid());
    client.detach();
    server.detach();
}

TEST(sim_transport, rx_queue_is_bounded)
{
    bench b;
    sim_transport_config cc;
    cc.local = b.client_ep;
    cc.rx_queue_capacity = 2;
    cc.sw_rx_latency = 1ms;
    sim_transport client{b.eng, b.net, b.client_node, cc};
    sim_transport_config sc;
    sc.local = b.server_ep;
    sc.tx_queue_capacity = 16;
    sim_transport server{b.eng, b.net, b.server_node, sc};
    callback_observer co;
    callback_observer so;
    std::vector<rx_record> crx;
    std::vector<rx_record> srx;
    std::vector<tx_record> ctx;
    std::vector<tx_record> stx;
    b.observe(client, co, crx, ctx);
    b.observe(server, so, srx, stx);
    const std::array<uint8_t, 4> p{};
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_EQ(server.send({b.client_ep, p, i, false}), errc::ok);
    }
    b.eng.run_all(1000);
    EXPECT_EQ(crx.size(), 2U);
    EXPECT_EQ(client.stats().rx_dropped, 3U);
    client.detach();
    server.detach();
}

TEST(sim_transport, destroyed_while_traffic_in_flight)
{
    bench b;
    sim_transport_config sc;
    sc.local = b.server_ep;
    sim_transport server{b.eng, b.net, b.server_node, sc};
    callback_observer so;
    ASSERT_EQ(server.attach(so), errc::ok);
    {
        sim_transport_config cc;
        cc.local = b.client_ep;
        auto client = std::make_unique<sim_transport>(b.eng, b.net, b.client_node, cc);
        callback_observer co;
        ASSERT_EQ(client->attach(co), errc::ok);
        const std::array<uint8_t, 4> p{};
        ASSERT_EQ(client->send({b.server_ep, p, 1, true}), errc::ok);
        ASSERT_EQ(server.send({b.client_ep, p, 2, false}), errc::ok);
        b.eng.run_for(50us);
        client->detach();
        client.reset();
    }
    b.eng.run_all(1000);
    EXPECT_EQ(b.net.stats(b.server_node, b.client_node).undeliverable, 1U);
    server.detach();
}

TEST(sim_transport, state_changes_are_reported_and_gate_traffic)
{
    bench b;
    sim_transport_config cc;
    cc.local = b.client_ep;
    cc.initial_state = sync::transport_state::unavailable;
    sim_transport client{b.eng, b.net, b.client_node, cc};
    callback_observer co;
    std::vector<sync::transport_state> states;
    co.on_state = [&](sync::transport_state s) { states.push_back(s); };
    ASSERT_EQ(client.attach(co), errc::ok);
    const std::array<uint8_t, 4> p{};
    EXPECT_EQ(client.send({b.server_ep, p, 1, false}), errc::unavailable);
    client.set_state(sync::transport_state::available);
    client.set_state(sync::transport_state::failed);
    client.set_state(sync::transport_state::failed);
    b.eng.run_all(100);
    EXPECT_EQ(states, (std::vector<sync::transport_state>{sync::transport_state::available,
                                                          sync::transport_state::failed}));
    EXPECT_EQ(client.send({b.server_ep, p, 1, false}), errc::unavailable);
    client.detach();
}

} // namespace
} // namespace chronos::sim
