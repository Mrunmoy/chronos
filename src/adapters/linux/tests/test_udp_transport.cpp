// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// Loopback tests on real sockets. Every wait is bounded by poll() timeouts.

#include "chronos/adapters/linux/posix_clocksource.hpp"
#include "chronos/adapters/linux/pthread_lock.hpp"
#include "chronos/adapters/linux/udp_transport.hpp"
#include "chronos/timekeeping/timekeeper.hpp"

#include "transport_contract.hpp"

#include <gtest/gtest.h>

#include <poll.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace chronos::adapters::linux_host
{
namespace
{

void pump_once(udp_transport& t, int max_wait_ms = 5)
{
    pollfd p{};
    p.fd = t.fd();
    p.events = t.poll_events();
    int timeout = t.poll_timeout_ms();
    timeout = (timeout < 0 || timeout > max_wait_ms) ? max_wait_ms : timeout;
    EXPECT_GE(::poll(&p, 1, timeout), 0);
    t.service();
}

sync::endpoint loopback(sync::endpoint::family fam, uint16_t port)
{
    if (fam == sync::endpoint::family::ipv4)
    {
        return sync::endpoint::ipv4(127, 0, 0, 1, port);
    }
    sync::endpoint e;
    e.fam = sync::endpoint::family::ipv6;
    e.address[15] = 1;
    e.port = port;
    return e;
}

udp_config config_for(sync::endpoint::family fam)
{
    udp_config c;
    c.local = loopback(fam, 0);
    return c;
}

struct received
{
    sync::endpoint from;
    std::vector<uint8_t> data;
    sync::transport_timestamp ts;
};

class recording_observer : public test::transport_contract::counting_observer
{
public:
    void on_receive(const sync::endpoint& from, std::span<const uint8_t> payload,
                    const sync::transport_timestamp& ts) noexcept override
    {
        rx.push_back({from, std::vector<uint8_t>(payload.begin(), payload.end()), ts});
    }
    void on_tx_complete(uint32_t token, errc status, const sync::transport_timestamp& ts) noexcept override
    {
        counting_observer::on_tx_complete(token, status, ts);
        tx_ts[token] = ts;
    }
    std::vector<received> rx;
    std::map<uint32_t, sync::transport_timestamp> tx_ts;
};

class udp_family_test : public ::testing::TestWithParam<sync::endpoint::family>
{
protected:
    void SetUp() override
    {
        if (a.open(config_for(GetParam())) != errc::ok || b.open(config_for(GetParam())) != errc::ok)
        {
            GTEST_SKIP() << "loopback for this address family is not available";
        }
    }
    udp_transport a;
    udp_transport b;
};

TEST_P(udp_family_test, satisfies_the_transport_contract)
{
    // Peer b is serviced too so its receive queue never fills.
    test::transport_contract::harness h{a, [&] {
                                            pump_once(a, 2);
                                            b.service();
                                        },
                                        b.local_endpoint()};
    test::transport_contract::run_all(h);
}

TEST_P(udp_family_test, loopback_exchange_with_software_timestamps)
{
    recording_observer oa;
    recording_observer ob;
    ASSERT_EQ(a.attach(oa), errc::ok);
    ASSERT_EQ(b.attach(ob), errc::ok);
    const sync::transport_caps caps = a.caps();
    if (!caps.software_rx_timestamps)
    {
        // e.g. qemu-user, which does not translate SO_TIMESTAMPNS; caps must say so honestly.
        GTEST_SKIP() << "socket timestamping not available on this kernel/emulator";
    }

    const std::array<uint8_t, 48> payload{0x23, 1, 2, 3, 4, 5};
    sync::tx_request req;
    req.destination = b.local_endpoint();
    req.payload = payload;
    req.token = 42;
    req.want_tx_timestamp = true;
    const auto before = static_cast<int64_t>(read_clock_ns(posix_clock::monotonic_raw));
    ASSERT_EQ(a.send(req), errc::ok);
    for (int i = 0; i < 200 && (ob.rx.empty() || oa.total_completions == 0); ++i)
    {
        pump_once(a);
        pump_once(b);
    }
    const auto after = static_cast<int64_t>(read_clock_ns(posix_clock::monotonic_raw));

    ASSERT_EQ(ob.rx.size(), 1U);
    EXPECT_EQ(ob.rx[0].data, std::vector<uint8_t>(payload.begin(), payload.end()));
    EXPECT_EQ(ob.rx[0].from, a.local_endpoint());
    const sync::transport_timestamp rx = ob.rx[0].ts;
    ASSERT_TRUE(rx.valid());
    EXPECT_EQ(rx.kind, sync::timestamp_kind::software);
    EXPECT_GE(rx.value.count() + rx.uncertainty.count(), before);
    EXPECT_LE(rx.value.count() - rx.uncertainty.count(), after);

    ASSERT_EQ(oa.completions[42], 1);
    EXPECT_EQ(oa.statuses[42], errc::ok);
    if (caps.software_tx_timestamps)
    {
        const sync::transport_timestamp tx = oa.tx_ts[42];
        ASSERT_TRUE(tx.valid()) << "kernel produced no software tx timestamp";
        EXPECT_GE(tx.value.count() + tx.uncertainty.count(), before);
        EXPECT_LE(tx.value.count() - tx.uncertainty.count(), after);
        // Causality: transmit precedes receive (within the stated uncertainties).
        EXPECT_LE(tx.value.count() - tx.uncertainty.count(), rx.value.count() + rx.uncertainty.count());
        EXPECT_EQ(a.stats().tx_timestamps, 1U);
    }
    a.detach();
    b.detach();
}

TEST_P(udp_family_test, consecutive_timestamped_sends_are_attributed_in_order)
{
    recording_observer oa;
    recording_observer ob;
    ASSERT_EQ(a.attach(oa), errc::ok);
    ASSERT_EQ(b.attach(ob), errc::ok);
    if (!a.caps().software_tx_timestamps)
    {
        GTEST_SKIP() << "no software tx timestamps";
    }
    const std::array<uint8_t, 8> p{};
    for (uint32_t t = 1; t <= 6; ++t)
    {
        sync::tx_request req;
        req.destination = b.local_endpoint();
        req.payload = p;
        req.token = t;
        req.want_tx_timestamp = (t % 2U) == 1U; // interleave untimestamped datagrams
        ASSERT_EQ(a.send(req), errc::ok);
    }
    for (int i = 0; i < 200 && oa.total_completions < 6; ++i)
    {
        pump_once(a);
        b.service();
    }
    ASSERT_EQ(oa.total_completions, 6);
    int64_t last = 0;
    for (uint32_t t = 1; t <= 6; t += 2)
    {
        ASSERT_TRUE(oa.tx_ts[t].valid()) << t;
        EXPECT_GT(oa.tx_ts[t].value.count(), last);
        last = oa.tx_ts[t].value.count();
    }
    EXPECT_EQ(a.stats().stale_timestamps, 0U);
    EXPECT_EQ(a.stats().tx_timestamp_timeouts, 0U);
}

INSTANTIATE_TEST_SUITE_P(families, udp_family_test,
                         ::testing::Values(sync::endpoint::family::ipv4, sync::endpoint::family::ipv6),
                         [](const auto& param_info) {
                             return std::string(param_info.param == sync::endpoint::family::ipv4 ? "ipv4" : "ipv6");
                         });

TEST(udp_transport, timestamps_in_the_injected_local_domain)
{
    const posix_clocksource cs;
    pthread_lock lock;
    timekeeping::timekeeper tk(cs, lock);
    ASSERT_EQ(tk.init(), errc::ok);
    udp_transport a(&tk);
    udp_transport b(&tk);
    ASSERT_EQ(a.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    ASSERT_EQ(b.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    recording_observer oa;
    recording_observer ob;
    ASSERT_EQ(a.attach(oa), errc::ok);
    ASSERT_EQ(b.attach(ob), errc::ok);
    const std::array<uint8_t, 8> p{};
    sync::tx_request req;
    req.destination = b.local_endpoint();
    req.payload = p;
    const int64_t before = tk.monotonic_now().time_since_epoch().count();
    ASSERT_EQ(a.send(req), errc::ok);
    for (int i = 0; i < 200 && ob.rx.empty(); ++i)
    {
        pump_once(a);
        pump_once(b);
    }
    const int64_t after = tk.monotonic_now().time_since_epoch().count();
    ASSERT_EQ(ob.rx.size(), 1U);
    if (!b.caps().software_rx_timestamps)
    {
        EXPECT_FALSE(ob.rx[0].ts.valid());
        GTEST_SKIP() << "socket timestamping not available on this kernel/emulator";
    }
    ASSERT_TRUE(ob.rx[0].ts.valid());
    EXPECT_GE(ob.rx[0].ts.value.count() + ob.rx[0].ts.uncertainty.count(), before);
    EXPECT_LE(ob.rx[0].ts.value.count() - ob.rx[0].ts.uncertainty.count(), after);
    // A timekeeper starts at zero, so this is far from CLOCK_MONOTONIC_RAW's value.
    EXPECT_LT(ob.rx[0].ts.value.count(), static_cast<int64_t>(cs.read()) - 1);
}

TEST(udp_transport, randomised_source_ports)
{
    udp_config c = config_for(sync::endpoint::family::ipv4);
    c.ports = port_selection::randomised;
    udp_transport t;
    ASSERT_EQ(t.open(c), errc::ok);
    std::set<uint16_t> ports;
    for (int i = 0; i < 8; ++i)
    {
        const uint16_t port = t.local_endpoint().port;
        EXPECT_GE(port, 1024U);
        ports.insert(port);
        ASSERT_EQ(t.rebind(), errc::ok);
    }
    // 8 uniform draws from 64512 ports: all equal with probability ~1e-34.
    EXPECT_GT(ports.size(), 1U);
}

TEST(udp_transport, closing_completes_outstanding_requests_as_unavailable)
{
    udp_transport a;
    udp_transport b;
    ASSERT_EQ(a.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    ASSERT_EQ(b.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    recording_observer o;
    ASSERT_EQ(a.attach(o), errc::ok);
    a.service();
    EXPECT_EQ(o.last_state, sync::transport_state::available);
    const std::array<uint8_t, 8> p{};
    sync::tx_request req;
    req.destination = b.local_endpoint();
    req.payload = p;
    req.token = 5;
    req.want_tx_timestamp = true;
    ASSERT_EQ(a.send(req), errc::ok);
    req.token = 6;
    ASSERT_EQ(a.send(req), errc::ok); // queued behind the timestamped one
    a.close();
    EXPECT_EQ(a.state(), sync::transport_state::unavailable);
    EXPECT_EQ(a.send(req), errc::unavailable);
    a.service();
    EXPECT_EQ(o.last_state, sync::transport_state::unavailable);
    EXPECT_EQ(o.total_completions, 2);
    // Token 5 may have been sent and timestamped before close(); token 6 never left while 5
    // awaited its timestamp. Without tx timestamps nothing waits and both were sent.
    EXPECT_EQ(o.statuses[6], a.caps().software_tx_timestamps ? errc::unavailable : errc::ok);
}

TEST(udp_transport, rejects_wrong_family_and_port_zero)
{
    udp_transport a;
    ASSERT_EQ(a.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    recording_observer o;
    ASSERT_EQ(a.attach(o), errc::ok);
    const std::array<uint8_t, 8> p{};
    sync::tx_request req;
    req.payload = p;
    req.destination = loopback(sync::endpoint::family::ipv6, 123);
    EXPECT_EQ(a.send(req), errc::invalid_argument);
    req.destination = loopback(sync::endpoint::family::ipv4, 0);
    EXPECT_EQ(a.send(req), errc::invalid_argument);
    udp_config bad;
    bad.local.fam = sync::endpoint::family::ethernet;
    udp_transport c;
    EXPECT_EQ(c.open(bad), errc::invalid_argument);
    EXPECT_EQ(a.open(config_for(sync::endpoint::family::ipv4)), errc::invalid_state);
}

TEST(udp_transport, detach_from_another_thread_waits_for_running_callbacks)
{
    udp_transport a;
    udp_transport b;
    ASSERT_EQ(a.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    ASSERT_EQ(b.open(config_for(sync::endpoint::family::ipv4)), errc::ok);
    std::atomic<bool> stop{false};
    std::thread loop([&] {
        while (!stop.load())
        {
            pump_once(b, 1);
        }
    });
    const std::array<uint8_t, 8> p{};
    sync::tx_request req;
    req.destination = b.local_endpoint();
    req.payload = p;
    recording_observer sender;
    ASSERT_EQ(a.attach(sender), errc::ok);
    for (int round = 0; round < 50; ++round)
    {
        // Observer lives only for this round: after detach() returns, no callback may touch it.
        auto* o = new recording_observer();
        ASSERT_EQ(b.attach(*o), errc::ok);
        for (int i = 0; i < 4; ++i)
        {
            const errc e = a.send(req);
            EXPECT_TRUE(e == errc::ok || e == errc::would_block);
            a.service();
        }
        b.detach();
        delete o;
    }
    stop.store(true);
    loop.join();
    a.detach();
}

} // namespace
} // namespace chronos::adapters::linux_host
