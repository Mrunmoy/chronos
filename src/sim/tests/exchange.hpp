// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

/// @file exchange.hpp
/// @brief Protocol-free request/response traffic used by scenario tests: an echo server that
///        returns its receive timestamp and leap flag, and a polling client that records
///        (t1, t2, t4) per exchange. Not NTP or PTP: just enough to observe clock relations.

#pragma once

#include "chronos/core/clock_reader.hpp"
#include "chronos/sim/sim_transport.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace chronos::sim::test
{

/// Reply layout: [0..7] request sequence, [8..15] server receive timestamp (ns),
/// [16] server leap indicator.
inline constexpr std::size_t k_reply_size = 17;

class echo_server
{
public:
    echo_server(sim_transport& transport, const core::clock_reader& clock)
        : m_transport(transport)
        , m_clock(clock)
    {
        m_observer.on_rx = [this](const sync::endpoint& src, std::span<const uint8_t> p,
                                  const sync::transport_timestamp& ts)
        {
            if (p.size() < 8)
            {
                return;
            }
            std::array<uint8_t, k_reply_size> reply{};
            std::memcpy(reply.data(), p.data(), 8);
            const int64_t t2 = ts.value.count();
            std::memcpy(reply.data() + 8, &t2, 8);
            reply[16] = static_cast<uint8_t>(m_clock.quality().leap);
            (void)m_transport.send({src, reply, 0, false});
            ++requests;
        };
        (void)m_transport.attach(m_observer);
    }
    ~echo_server()
    {
        m_transport.detach();
    }
    echo_server(const echo_server&) = delete;
    echo_server& operator=(const echo_server&) = delete;

    uint64_t requests{0};

private:
    sim_transport& m_transport;
    const core::clock_reader& m_clock;
    callback_observer m_observer;
};

struct exchange_result
{
    uint64_t sequence;
    int64_t t1;
    int64_t t2;
    int64_t t4;
    uint8_t leap;
};

class poll_client
{
public:
    poll_client(engine& eng, sim_transport& transport, sync::endpoint server)
        : m_engine(eng)
        , m_transport(transport)
        , m_server(server)
    {
        m_observer.on_tx = [this](uint32_t token, errc status, const sync::transport_timestamp& ts)
        {
            if (status == errc::ok && token < m_t1.size())
            {
                m_t1[token] = ts.value.count();
            }
        };
        m_observer.on_rx = [this](const sync::endpoint&, std::span<const uint8_t> p,
                                  const sync::transport_timestamp& ts)
        {
            if (p.size() != k_reply_size)
            {
                return;
            }
            uint64_t seq = 0;
            int64_t t2 = 0;
            std::memcpy(&seq, p.data(), 8);
            std::memcpy(&t2, p.data() + 8, 8);
            if (seq >= m_t1.size() || m_answered[seq])
            {
                return; // duplicate
            }
            m_answered[seq] = true;
            results.push_back({seq, m_t1[seq], t2, ts.value.count(), p[16]});
            if (on_result)
            {
                on_result(results.back());
            }
        };
        (void)m_transport.attach(m_observer);
    }
    ~poll_client()
    {
        stop();
        m_transport.detach();
    }
    poll_client(const poll_client&) = delete;
    poll_client& operator=(const poll_client&) = delete;

    void start(true_time first, nanoseconds period)
    {
        m_event = m_engine.schedule_periodic(first, period, [this] { poll(); });
    }
    void stop()
    {
        m_engine.cancel(m_event);
    }

    std::vector<exchange_result> results;
    std::function<void(const exchange_result&)> on_result;
    uint64_t sent{0};
    uint64_t refused{0};

private:
    void poll()
    {
        const auto seq = static_cast<uint64_t>(m_t1.size());
        m_t1.push_back(0);
        m_answered.push_back(false);
        std::array<uint8_t, 48> request{};
        std::memcpy(request.data(), &seq, 8);
        if (m_transport.send({m_server, request, static_cast<uint32_t>(seq), true}) == errc::ok)
        {
            ++sent;
        }
        else
        {
            ++refused;
        }
    }

    engine& m_engine;
    sim_transport& m_transport;
    sync::endpoint m_server;
    callback_observer m_observer;
    event_id m_event{0};
    std::vector<int64_t> m_t1;
    std::vector<bool> m_answered;
};

} // namespace chronos::sim::test
