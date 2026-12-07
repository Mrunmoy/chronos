// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

// The simulator workstream's reusable datagram_transport contract suite, run against the
// Linux UDP transport over IPv4 loopback.

#include "chronos/adapters/linux/udp_transport.hpp"
#include "chronos/sim/testing/transport_contract.hpp"

#include <gtest/gtest.h>

#include <poll.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace chronos::adapters::linux_host
{
namespace
{

class peer_observer final : public sync::transport_observer
{
public:
    void on_transport_state(sync::transport_state) noexcept override
    {
    }
    void on_receive(const sync::endpoint&, std::span<const uint8_t> payload,
                    const sync::transport_timestamp&) noexcept override
    {
        received.emplace_back(payload.begin(), payload.end());
    }
    void on_tx_complete(uint32_t, errc, const sync::transport_timestamp&) noexcept override
    {
    }
    std::vector<std::vector<uint8_t>> received;
};

class udp_harness
{
public:
    static constexpr bool k_can_be_available = true;
    static constexpr bool k_can_hold_tx = false;

    udp_harness()
    {
        m_config.local = sync::endpoint::ipv4(127, 0, 0, 1, 0);
        EXPECT_EQ(m_dut.open(m_config), errc::ok);
        EXPECT_EQ(m_peer.open(m_config), errc::ok);
        EXPECT_EQ(m_peer.attach(m_peer_obs), errc::ok);
    }

    sync::datagram_transport& transport()
    {
        return m_dut;
    }

    /// Link loss is modelled by closing the socket; restoring it reopens on a fresh port.
    bool set_available(bool available)
    {
        if (!available)
        {
            m_dut.close();
            return true;
        }
        return m_dut.fd() >= 0 || m_dut.open(m_config) == errc::ok;
    }

    void hold_tx(bool)
    {
    }

    /// Service both ends until a few consecutive rounds see no socket activity and no transmit
    /// timestamp is outstanding (bounded: at most ~100 ms).
    void pump()
    {
        int quiet = 0;
        for (int i = 0; i < 100 && quiet < 3; ++i)
        {
            std::array<pollfd, 2> fds{};
            int n = 0;
            for (udp_transport* t : {&m_dut, &m_peer})
            {
                if (t->fd() >= 0)
                {
                    fds[static_cast<size_t>(n)].fd = t->fd();
                    fds[static_cast<size_t>(n)].events = POLLIN;
                    ++n;
                }
            }
            const int ready = ::poll(fds.data(), static_cast<nfds_t>(n), 1);
            m_dut.service();
            m_peer.service();
            quiet = (ready == 0 && m_dut.poll_timeout_ms() < 0) ? quiet + 1 : 0;
        }
    }

    sync::endpoint peer()
    {
        return m_peer.local_endpoint();
    }

    std::vector<std::vector<uint8_t>> peer_received()
    {
        return m_peer_obs.received;
    }

    bool send_from_peer(std::span<const uint8_t> payload)
    {
        if (m_dut.fd() < 0)
        {
            return false;
        }
        sync::tx_request r;
        r.destination = m_dut.local_endpoint();
        r.payload = payload;
        return m_peer.send(r) == errc::ok;
    }

private:
    udp_config m_config{};
    udp_transport m_dut;
    udp_transport m_peer;
    peer_observer m_peer_obs;
};

using harnesses = ::testing::Types<udp_harness>;

} // namespace
} // namespace chronos::adapters::linux_host

namespace chronos::sim::testing
{
INSTANTIATE_TYPED_TEST_SUITE_P(linux_udp, datagram_transport_contract,
                               ::chronos::adapters::linux_host::harnesses);
} // namespace chronos::sim::testing
